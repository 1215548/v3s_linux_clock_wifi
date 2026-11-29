# V3s + TF-WiFi-8723BS：连 WiFi、开热点、手机传图做壁纸

Lichee Pi Zero（V3s，800×480 LCD，内核 5.2.0）+ TF-WiFi-8723BS（SDIO，插 Dock 的 MMC1 槽）。2026-11-29/30 一晚上做的事：先让 MMC1 认到这张 SDIO 卡，装驱动和固件出 `wlan0`，用从源码编的 `wpa_supplicant` 连上 iPhone 热点和 ChinaNet（H3C NX30PRO 连不上，见下），再用从源码编的 `hostapd` 开热点 `V3s-AP`，配上纯 C 的 DHCP 服务器和壁纸上传服务器，手机连热点、打开 `http://192.168.10.1:8080` 传图，屏上 2 秒内换壁纸。

**分支说明**：`main` 分支只有这一个 README（大纲）。全部文件、代码、二进制和下面的分文档都在 `debug` 分支。

## 大纲

| # | 主题 | 文档 |
|---|---|---|
| 01 | MMC1 开启：DTB 改 3 处，LED/按键引脚冲突 | [docs/01-mmc1-dtb.md](https://github.com/1215548/v3s_linux_clock_wifi/blob/debug/docs/01-mmc1-dtb.md) |
| 02 | RTL8723BS 驱动与固件：从 MMC1 到 wlan0 | [docs/02-rtl8723bs-driver.md](https://github.com/1215548/v3s_linux_clock_wifi/blob/debug/docs/02-rtl8723bs-driver.md) |
| 03 | WiFi 客户端：iw、wpa_supplicant、连路由器与手机热点 | [docs/03-wifi-client.md](https://github.com/1215548/v3s_linux_clock_wifi/blob/debug/docs/03-wifi-client.md) |
| 04 | WiFi 热点（AP）：hostapd、驱动 bug 与 pertid 补丁 | [docs/04-wifi-ap.md](https://github.com/1215548/v3s_linux_clock_wifi/blob/debug/docs/04-wifi-ap.md) |
| 05 | 手机传图做壁纸：AP + DHCP + 上传服务器 | [docs/05-wallpaper-ap.md](https://github.com/1215548/v3s_linux_clock_wifi/blob/debug/docs/05-wallpaper-ap.md) |
| 06 | 脚本：自启、一键开热点、安全重启 | [docs/06-scripts.md](https://github.com/1215548/v3s_linux_clock_wifi/blob/debug/docs/06-scripts.md) |

## 快速开始

客户端（连家里 WiFi）：

```bash
insmod /ko_path/cfg80211.ko
insmod /ko_path/r8723bs.ko
ip link set wlan0 up
wpa_supplicant -B -i wlan0 -c /etc/wpa_supplicant.conf
wpa_cli -i wlan0 status        # wpa_state=COMPLETED
udhcpc -i wlan0 -n -q -t 3
```

热点 + 传壁纸（一键，见 [06](https://github.com/1215548/v3s_linux_clock_wifi/blob/debug/docs/06-scripts.md)）：

```bash
sh scripts/start_ap.sh
# 手机连 V3s-AP，打开 http://192.168.10.1:8080 传图
```

安全重启：`sh scripts/safe_reboot.sh`（先卸驱动再 `reboot`，避开关机 data-error 循环）。

## 文件布局（debug 分支）

```
README.md
docs/01-mmc1-dtb.md … docs/06-scripts.md
dtb/            补好的 dtb + 反编译 dts（MMC1 开启）
drivers/        build_r8723bs.sh（编模块的脚本；.ko 本身不在仓库里，见下）
firmware/rtlwifi/  rtl8723bs_nic.bin（必需）+ rtl8723bs_wowlan.bin
tools/iw/       iw 4.9 + libnl .so.200
tools/wpa_supplicant/  wpa_supplicant / wpa_cli / wpa_passphrase（2.10，从源码编）
tools/hostapd/  hostapd / hostapd_cli（2.10，从源码编）
tools/dhcp_server/  dhcp_server + dhcp_server.c（纯 C，静态）
tools/wallpaper_server/  wallpaper_server + 源码 + www/index.html（纯 C，不用 Python）
tools/led_fix/  led.c + led_app（DTB 禁 leds 后的修正版）
wallpaper/      www/index.html + Python 上传服务器 + LVGL 壁纸程序（源码 + ARM 静态版）
scripts/        S99wifi、S99ap、start_ap.sh、safe_reboot.sh、check_ap.sh、hostapd-open.conf
patches/        rtl8723bs-pertid.patch（AP 模式驱动 bug 的一行补丁）
```

每个放文件的目录里都有 `FILES.md`，列了文件名、大小、sha256。

## 已验证 / 未验证

已验证（板上实测，2026-11-29/30）：

- 补好的 dtb 生效，MMC1 认到 SDIO 卡（vendor `0x024c` / device `0xb723`），`wlan0` 出现，MAC `0c:cf:89:32:c3:7e`
- iPhone 13 热点连上，`ping www.baidu.com` 25/25、0 丢包、平均 42ms；ChinaNet-b66b `wpa_state=COMPLETED`
- 手机连开放 AP 拿到 DHCP 的 IP `192.168.10.20`（租期 3600s），`POST /upload` 成功，`/data/wallpaper.truecolor` 落盘 1,536,000 字节

未验证 / 待办：

- **打了 pertid 补丁的 `r8723bs.ko` 还没在板上实测过**：AP 模式下 WPA2 握手超时（`deauth reason 15`）、无密码也连不上，根因是驱动 bug（见 [04](https://github.com/1215548/v3s_linux_clock_wifi/blob/debug/docs/04-wifi-ap.md)），补丁已给出，Armbian 上有人说单打这个补丁还不够
- **壁纸屏上显示还没验证**：上传成功后屏幕没变，当时 `lvgl_demo_wallpaper` 还没传到板上，传上去跑起来再看
- **`r8723bs.ko` 不在仓库里**：它是在 Ubuntu 虚拟机内核树里编的（`LINUX/New_PI_linux_zero_5_2/linux/drivers/staging/rtl8723bs/r8723bs.ko`，683.2KB），见 [02](https://github.com/1215548/v3s_linux_clock_wifi/blob/debug/docs/02-rtl8723bs-driver.md)
- H3C NX30PRO（SSID `Tenda_540EE0`）始终连不上：`auth` 过、`assoc` 不过，`b+g+n`、`20M`、信道 6、`OFDMA`/`TWT`/`MU-MIMO` 全关、功率改标准都试过无效，判断是 beacon 里还带 Wi-Fi 6 的 HE 信息，老驱动解析不过
