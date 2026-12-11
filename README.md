# V3s + TF-WiFi-8723BS：连 WiFi、开热点、手机传图做壁纸

Lichee Pi Zero（V3s，800×480 LCD，内核 5.2.0）+ TF-WiFi-8723BS（SDIO，插 Dock 的 MMC1 槽）。2026-11-29/30 一晚上做的事：先让 MMC1 认到这张 SDIO 卡，装驱动和固件出 `wlan0`，用从源码编的 `wpa_supplicant` 连上 iPhone 热点和 ChinaNet（H3C NX30PRO 连不上，见下），再用从源码编的 `hostapd` 开热点 `V3s-AP`，配上纯 C 的 DHCP 服务器和壁纸上传服务器，手机连热点、打开 `http://192.168.10.1:8080` 传图，屏上 2 秒内换壁纸。

**分支说明**：`main` 分支只有这一个 README（大纲）和 `scripts/S99clockui`。其余全部文件、代码、二进制和下面的分文档都在 `debug` 分支。

**最新发布 [V0.3](https://github.com/1215548/v3s_linux_clock_wifi/releases/tag/V0.3)**（2026-12-11）：时钟 UI v2.21——v2.15 NTP 更新间隔；v2.16 FCEUX 整合替代 InfoNES；v2.17 音频设置；v2.18 真录音 + 真 MP3；v2.19 游戏时音频（游戏声音 / 音乐随机播放）；v2.20 AAC/M4A 播放 + 进度条拖动；v2.21 MP3 列表提速 + 进游戏停手动播放。源码在 `clock_ui/`，交付包在 `releases/v2.21/`，技术说明见 [09](https://github.com/1215548/v3s_linux_clock_wifi/blob/debug/docs/09-v0.3-clock-ui-technical-notes.md)（[07](https://github.com/1215548/v3s_linux_clock_wifi/blob/debug/docs/07-v0.1-clock-ui-technical-notes.md) 为 V0.1 底本，[08](https://github.com/1215548/v3s_linux_clock_wifi/blob/debug/docs/08-v0.2-clock-ui-technical-notes.md) 为 V0.2 增量）。

## 大纲

| # | 主题 | 文档 |
|---|---|---|
| 01 | MMC1 开启：DTB 改 3 处，LED/按键引脚冲突 | [docs/01-mmc1-dtb.md](https://github.com/1215548/v3s_linux_clock_wifi/blob/debug/docs/01-mmc1-dtb.md) |
| 02 | RTL8723BS 驱动与固件：从 MMC1 到 wlan0 | [docs/02-rtl8723bs-driver.md](https://github.com/1215548/v3s_linux_clock_wifi/blob/debug/docs/02-rtl8723bs-driver.md) |
| 03 | WiFi 客户端：iw、wpa_supplicant、连路由器与手机热点 | [docs/03-wifi-client.md](https://github.com/1215548/v3s_linux_clock_wifi/blob/debug/docs/03-wifi-client.md) |
| 04 | WiFi 热点（AP）：hostapd、驱动 bug 与 pertid 补丁 | [docs/04-wifi-ap.md](https://github.com/1215548/v3s_linux_clock_wifi/blob/debug/docs/04-wifi-ap.md) |
| 05 | 手机传图做壁纸：AP + DHCP + 上传服务器 | [docs/05-wallpaper-ap.md](https://github.com/1215548/v3s_linux_clock_wifi/blob/debug/docs/05-wallpaper-ap.md) |
| 06 | 脚本：自启、一键开热点、安全重启 | [docs/06-scripts.md](https://github.com/1215548/v3s_linux_clock_wifi/blob/debug/docs/06-scripts.md) |
| 07 | 时钟 UI V0.1：LVGL 移植、益智游戏、测试、上传接口、天气、菜单项、源码说明 | [docs/07-v0.1-clock-ui-technical-notes.md](https://github.com/1215548/v3s_linux_clock_wifi/blob/debug/docs/07-v0.1-clock-ui-technical-notes.md) |
| 08 | 时钟 UI V0.2：STA 上传、IP 提示行、壁纸后台自动更新 | [docs/08-v0.2-clock-ui-technical-notes.md](https://github.com/1215548/v3s_linux_clock_wifi/blob/debug/docs/08-v0.2-clock-ui-technical-notes.md) |
| 09 | 时钟 UI V0.3：NTP 间隔、FCEUX 整合、音频全套（录音/MP3/AAC/游戏时音频）、问题与知识 | [docs/09-v0.3-clock-ui-technical-notes.md](https://github.com/1215548/v3s_linux_clock_wifi/blob/debug/docs/09-v0.3-clock-ui-technical-notes.md) |
| 10 | 远程调试：静态 gdbserver 部署、VS Code launch.json、会话生命周期、传输与报错速查 | [docs/10-remote-debug-gdbserver.md](https://github.com/1215548/v3s_linux_clock_wifi/blob/debug/docs/10-remote-debug-gdbserver.md) |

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

## 时钟 UI（V0.1）

LVGL 8.3 时钟应用，800×480 横屏 + 竖屏（左边缘朝上）：首页时钟、环形菜单（网络设置、壁纸设置、系统说明、NES 游戏、设备详情、时间设置、AI 对话、天气、益智游戏、返回首页）、全局 toast、拼音输入法、和风天气屏、五子棋/数独。技术说明见 [07](https://github.com/1215548/v3s_linux_clock_wifi/blob/debug/docs/07-v0.1-clock-ui-technical-notes.md)。

安装：`v3s_clock_ui` → `/usr/bin/`，`wallpaper_server` → `/usr/bin/`，`index.html` → `/www/index.html`，重启应用。交付包在 `releases/v2.12.1/v3s_clock_ui_v2_12_1_oldtc_slim.zip`（sha256 `d67b107f…`）。编译必须用 ARM GNU 8.3 老工具链——新工具链编出的 `pthread_create` 在内核 5.2.0 上闪退（`__clone3` 问题，见 [07 §1](https://github.com/1215548/v3s_linux_clock_wifi/blob/debug/docs/07-v0.1-clock-ui-technical-notes.md)）。宿主机测试 1506 PASS（含像素级格线测试）；板上格线验证待确认。

## 时钟 UI（V0.2）

v2.13 + v2.14（2026-12-03/06）。v2.13：STA 连上 WiFi 后自动起 `wallpaper_server`（手机连同一热点、打开 V3s 的 STA IP:8080 就能传壁纸，2026-12-03 板测可用），壁纸设置屏加 IP 提示行（有 IP 显示地址和上传链接，无 IP 显示“未联网，无 IP”）。v2.14：壁纸网络自动更新改为后台触发——来源=网络、间隔=5 分钟时，不用进壁纸设置页，每 5 分钟自动下载一张随机壁纸并设为系统壁纸（v2.13 的 bug：判断写在壁纸页分支里，首页时根本不执行）。技术说明见 [08](https://github.com/1215548/v3s_linux_clock_wifi/blob/debug/docs/08-v0.2-clock-ui-technical-notes.md)。

安装：只换 `v3s_clock_ui` → `/usr/bin/`，重启应用。交付包在 `releases/v2.14/v3s_clock_ui_v2_14_oldtc_slim.zip`（sha256 `4bf43ae3…f79f`；v2.13 的包一并入库在 `releases/v2.13/`）。编译必须用 ARM GNU 8.3 老工具链（`__clone3` 问题，见 [07 §1](https://github.com/1215548/v3s_linux_clock_wifi/blob/debug/docs/07-v0.1-clock-ui-technical-notes.md)）。宿主机测试 1567 PASS，0 FAIL；v2.14 板测待确认。注意：本版 `APP_VERSION` 仍为 `v2.13`（设备详情屏显示的版本号），见 [08 附录 A](https://github.com/1215548/v3s_linux_clock_wifi/blob/debug/docs/08-v0.2-clock-ui-technical-notes.md)。

## 时钟 UI（V0.3）

v2.15 → v2.21（2026-12-07/11）。这一段主线是音频从无到有：v2.15 NTP 更新间隔（板无 RTC，时钟整夜漂移几秒）；v2.16 FCEUX 整合替代 InfoNES（nespad 手柄、uinput 补加载、下滑退出，v2.16.1/2 修中文 ROM 列表）；v2.17 音频设置屏（音量/静音/DAC 存 `/data/audio.conf`，与 FCEUX 共用）；v2.18 真录音（arecord 子进程、最多 10 条）+ 真 MP3（minimp3 子进程），移除网络电台占位；v2.19 游戏时音频（声卡独占二选一：游戏声音或随机音乐，FCEUX 带 `SDL_AUDIODRIVER=dummy`），附带修列表首进为空；v2.20 AAC/M4A 播放（FAAD2 + 自写解复用，按文件头嗅探，改后缀的 AAC 也能播）+ 进度条拖动 seek；v2.21 MP3 列表提速（时长改 Xing 头/码率估算，不再全文件扫描）+ 进游戏先停手动播放。音频 bring-up 的关键一坑：DTB 路由漏 `HPCOM` 致耳机虚拟地不上电（CTIA 没声、OMTP 能响），DTB v3 一行修复。技术说明见 [09](https://github.com/1215548/v3s_linux_clock_wifi/blob/debug/docs/09-v0.3-clock-ui-technical-notes.md)，含每个问题的根因、解法、所需知识与核心代码摘录。

安装：只换 `v3s_clock_ui` → `/usr/bin/`，重启应用（游戏需板上另有 `/usr/bin/fceux`、`/usr/bin/nespad`、`uinput.ko`；录音需 `/usr/bin/arecord` 与 `/usr/share/alsa/` 配置）。交付包在 `releases/v2.21/v3s_clock_ui_v2_21_oldtc_slim.zip`（sha256 `009c80ad…fefe`）。编译必须用 ARM GNU 8.3 老工具链（`__clone3` 问题，见 [07 §1](https://github.com/1215548/v3s_linux_clock_wifi/blob/debug/docs/07-v0.1-clock-ui-technical-notes.md)）。宿主机测试 1816 PASS，0 FAIL；v2.21 板测待确认（清单见 [09 §9](https://github.com/1215548/v3s_linux_clock_wifi/blob/debug/docs/09-v0.3-clock-ui-technical-notes.md)）。

## 开机自启

自启有两条路，二选一，不用两个都做：

**方式一：S 文件**——把脚本放进 `/etc/init.d/S99xxx`。inittab 里本来就有一行 `::sysinit:/etc/init.d/rcS`，开机 init 跑 rcS，rcS 再把所有 S 文件按顺序跑一遍。适合要按顺序启动、还要能 stop/restart 管理的程序。

**方式二：inittab 直接写**——加一行 `::once:/路径/程序`，开机就跑一次，不用 S 文件。适合简单、跑起来就不管的程序。`::respawn` 则是程序死了自动再拉起来。

时钟 UI 走方式一，`scripts/S99clockui`（start/stop/restart，日志 `/tmp/clockui.log`）：

```bash
cp scripts/S99clockui /etc/init.d/S99clockui
chmod +x /etc/init.d/S99clockui
```

注意两点：

- **必须停掉 InfoNES 的自启**：它走方式二，`/etc/inittab` 里的 `::once:/usr/create_by_E/start_infones.sh`。init 是先跑完 rcS 再跑 inittab 的 `::once`，不注释这行，InfoNES 会在 UI 之后启动并抢走 fb0。注释掉即可，游戏仍可从 UI 菜单里进。
- **S99clockui、S99wifi、S99ap 三选一**：UI 开机自己连保存过的 WiFi（会卸了重载驱动再连），留多个会抢网卡。不用的改名成不以 S 开头的名字（如 `wifi.off`）即停用。

命名规则：`S` 开头表示开机启动，数字是执行顺序（`S??*`，两位数，00–99，`S99` 最后）；`K` 开头表示关机时执行（如 `KS99Led`）。没有 `S100`——真起这个名，按字符排序它会排在 `S99` 前面，反而达不到最后执行的目的。

## 文件布局（debug 分支）

```
README.md
docs/01-mmc1-dtb.md … docs/10-remote-debug-gdbserver.md
clock_ui/       时钟 UI v2.21 源码（LVGL 8.3、src/、test/、web_src/、www/）
releases/v2.12.1/  V0.1 交付包 v3s_clock_ui_v2_12_1_oldtc_slim.zip
releases/v2.13/  V0.2 一并入库的 v2.13 交付包 v3s_clock_ui_v2_13_oldtc_slim.zip
releases/v2.14/  V0.2 交付包 v3s_clock_ui_v2_14_oldtc_slim.zip
releases/v2.21/  V0.3 交付包 v3s_clock_ui_v2_21_oldtc_slim.zip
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
scripts/        S99wifi、S99ap、S99clockui、start_ap.sh、safe_reboot.sh、check_ap.sh、hostapd-open.conf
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
