# 05 — 手机传图做壁纸：AP + DHCP + 上传服务器

日期：2026-11-29。承接 [04](04-wifi-ap.md)：AP 模式下 WPA2 握手仍有驱动 bug，开放 AP 在重启后可被手机看到并尝试连接。

目标链路：手机连 `V3s-AP` → 拿 IP → 打开 `http://192.168.10.1:8080` → 选图、裁成 800×480 → 传到板上 → 屏上换壁纸。

## 为什么不用 Python

板上 `which udhcpd` 和 `which python3` 都没有。原来的上传服务器是 Python 标准库写的（`wallpaper/server/upload_server.py`），板上跑不起来；BusyBox 的 `udhcpd` 也没有，`hostapd` 只建 AP 不发 IP，手机连上后拿不到 IP 就打不开 `:8080`。两个缺口都用纯 C 程序补上了。

## DHCP：tiny C 服务器（`tools/dhcp_server/`）

`dhcp_server` 431,828 字节，单文件 `dhcp_server.c`（只用 libc），静态链接，无 glibc 版本依赖。

| 设置 | 值 |
|---|---|
| 服务器 IP | 192.168.10.1（wlan0） |
| 地址池 | 192.168.10.20 – 192.168.10.100 |
| 租期 | 3600 秒（1 小时） |
| 掩码 / 网关 | 255.255.255.0 / 192.168.10.1 |
| DNS | 114.114.114.114、8.8.8.8（板上没有 DNS 服务器，不用 192.168.10.1） |

行为：`DHCPDISCOVER` → `DHCPOFFER`，`DHCPREQUEST` → `DHCPACK`/`DHCPNAK`，`DHCPRELEASE`/`DHCPDECLINE` 释放，租约记在内存并持久化到 `/tmp/dhcp.leases`，每次 OFFER/ACK/NAK/RELEASE 都打日志。

实测日志（2026-11-30 00:06–00:07）：手机（随机 MAC `6a:98:a9:6a:e0:c5`）一开始只收到重复 `OFFER 192.168.10.20`，中间 `lease expired`、`ap recv disassoc reason code(8)` 反复断开重连，最后一次成功：

```
[00:06:09] OFFER 192.168.10.20 to 6a:98:a9:6a:e0:c5
[00:06:10] ACK 192.168.10.20 to 6a:98:a9:6a:e0:c5 (selecting, lease 3600s)
```

手机拿到 `192.168.10.20`。如果 DHCP 始终拿不到 IP，手机上设静态 IP 也能绕过：IP `192.168.10.20`，掩码 `255.255.255.0`，网关 `192.168.10.1`。

## 上传服务器：纯 C 版（`tools/wallpaper_server/`）

`wallpaper_server` 431,332 字节，静态链接；源码 `wallpaper_server.c`（单文件，只用 libc）；`www/index.html` 是原版上传页，一个字没改。协议和 Python 版完全相同：

| 请求 | 说明 |
|---|---|
| `GET /` 或 `GET /index.html` | 上传页 |
| `GET /status` | `{"has_wallpaper": true/false, "size": 字节数, "mtime": 秒}` |
| `GET /wallpaper.png` / `GET /preview` | 当前壁纸预览 PNG，没有返回 404 |
| `POST /upload` | multipart/form-data，字段 **`wallpaper`**（必填）和 **`preview`**（可选） |

上传字段：`wallpaper` 是 TRUE_COLOR 32bpp BGRA，800×480×4 = **1,536,000 字节**，尺寸不对返回 400；`preview` 是 PNG 预览图，须以 PNG 魔数开头且 < 5 MB。写入是原子的：先写 `wallpaper.truecolor.tmp` 再 `rename()` 到 `/data/wallpaper.truecolor`，LVGL 程序每 2 秒看 mtime，不会读到一半的文件。

**启动目录的坑**：服务器默认 `--root ./www --data /data --port 8080`。`./www` 是相对路径——从 `/` 启动，`./www` 就是 `/www`，对；从 `/www` 启动，`./www` 就是 `/www/www`，错，页面会报 `{"ok":false,"err":not found}`。文件本身在 `/www/index.html` 是对的，不要 `mkdir www; mv index.html ./www` 去凑目录，正确做法是：

```bash
killall wallpaper_server
wallpaper_server --root /www --port 8080 &
```

或 `cd / && wallpaper_server &`。

## 像素格式：TRUE_COLOR 32bpp，不是 RGB888 / PNG

浏览器把 canvas 像素打包成 LVGL 的 `LV_IMG_CF_TRUE_COLOR`：每像素 4 字节，内存顺序 **B,G,R,A**（A 固定 0xFF），文件 `/data/wallpaper.truecolor`，共 1,536,000 字节。刻意不用 RGB888 / PNG，原因都已核对过 LVGL 8.3 源码：PNG 不行（`LV_USE_PNG=0`、`LV_USE_FS_STDIO=0`），RGB888 不行（`lv_img_cf_get_px_size()` 对 RGB888 返回 0，软件渲染也没有 RGB888 分支，会黑屏）。LVGL 堆只有 512KB，一张 800×480 的图放不下，这里用系统 `malloc`（1.5MB），只把指针交给 LVGL。重活全在手机浏览器里干（解码、裁剪、缩放、打包），V3s 只写文件、不处理图片。

## 壁纸显示程序（`wallpaper/board/`）

`lvgl_demo_wallpaper` 948,496 字节，ARM 静态版，BuildID `4b8178cd54f6527cbde4d9b422373eefce939794`；源码 `main_wallpaper.c`，编译脚本 `build_wallpaper.sh`。没壁纸时显示深色底 + 提示条；有壁纸时全屏显示，每 2 秒看 `/data/wallpaper.truecolor` 的 mtime，变了就重载。

注意：`InfoNES` 占着帧缓冲时壁纸画不上去，先 `killall -9 InfoNES`（`kill -130` 是错的：`kill` 后面直接跟 PID，`kill 130`；`-9` 是信号，放 PID 前面，`kill -9 130`；按名字杀更省事，`killall wallpaper_server`）。

## 实测（2026-11-30 00:18，已通过）

```
[00:18:44] POST /upload (1635538 bytes)
[00:18:44] upload ok: 1536000 bytes -> /data/wallpaper.truecolor
[00:18:44] GET /status (0 bytes)
[00:18:44] GET /wallpaper.png (0 bytes)
```

两次上传都成功，落盘 1,536,000 字节。**屏上显示还没验证**：上传成功后屏幕没有变化，当时 `lvgl_demo_wallpaper` 还没传到板上（它在 `wallpaper/board/` 里，拷到 `/usr/bin/` 并 `chmod +x` 后跑 `lvgl_demo_wallpaper &`），传上去跑起来再看 2 秒内换不换图。

## 完整启动顺序（AP 模式）

```bash
killall wpa_supplicant
rm -f /var/run/wpa_supplicant/wlan0
ip link set wlan0 up
ip addr add 192.168.10.1/24 dev wlan0
hostapd -B /etc/hostapd.conf
dhcp_server &
wallpaper_server --root /www --port 8080 &
lvgl_demo_wallpaper &
```

一键版见 [06](06-scripts.md) 的 `start_ap.sh`。
