# 06 — 脚本：自启、一键开热点、安全重启

日期：2026-11-29/30。所有脚本都在 `scripts/`。

## S99wifi（客户端自启，修正版）

`scripts/S99wifi`，放 `/etc/init.d/S99wifi` 并 `chmod +x`。`start`：`insmod cfg80211.ko` → `insmod r8723bs.ko` → `sleep 2` → `ip link set wlan0 up` → `wpa_supplicant -B` → `udhcpc -i wlan0 -n -q -t 3`。`stop`：停 `wpa_supplicant`/`udhcpc` → `wlan0 down` → `rmmod r8723bs`/`cfg80211`。

两个坑都是实测撞上的（详见 [03](03-wifi-client.md)）：`udhcpc` 不加 `-n -q -t 3` 会一直 `sending discover` 卡启动；`S99wifi.off` 禁不掉——`rcS` 跑 `/etc/init.d/S??*`，以 `S99` 开头的文件都会跑，要禁就改成 `wifi.off`。

## S99ap / start_ap.sh（一键开热点）

`scripts/S99ap` 是开机自启版，`scripts/start_ap.sh` 是手动版，内容相同（`start_ap.sh` 是后来的版本，见下）。一个命令按顺序跑完：停 `wpa_supplicant` → 配 `192.168.10.1` → 起 `hostapd` → 起 `dhcp_server` → 起 `wallpaper_server`（`:8080`）。`stop`：停掉三个服务，`wlan0 down`，`rmmod r8723bs`。

用它之前先把客户端自启禁掉（把 `/etc/init.d/S99wifi` 改成 `/etc/init.d/wifi.off`，别改成 `S99wifi.off`）。一张卡一次只能做一件事，`S99wifi` 和 `S99ap` 不要同时开。

## start_ap.sh + safe_reboot.sh（`scripts/`，2026-11-30 00:01 版）

`scripts/start_ap.sh`：

```bash
sh start_ap.sh
```

停 `wpa_supplicant` → 配 `192.168.10.1` → 起 `hostapd` → `dhcp_server` → `wallpaper_server`，最后打印 `ip addr` 和三个进程。

`scripts/safe_reboot.sh`：

```bash
sh safe_reboot.sh
```

停 `hostapd`/`wpa_supplicant`/`dhcp_server`/`wallpaper_server` → `wlan0 down` → `rmmod r8723bs` → `reboot`。不这样停，`reboot` 时会刷 `sunxi-mmc 1c10000.mmc: data error, sending stop command` 循环。实测日志：`RTL8723BS: module exit start`、`rtw_ndev_uninit(wlan0)`，然后重启。

## check_ap.sh / hostapd-open.conf（开放 AP 排查）

`scripts/check_ap.sh` + `scripts/hostapd-open.conf`：先停 `hostapd`（停掉后手机上 `V3s-Open` 应该立刻消失，消失不了就说明这热点不是板子发的），再以前台调试模式跑 15 秒抓日志，grep 所有 `WPA/RSN` 行——一行都没有就是 beacon 真开放，问题在 iPhone 缓存；有 `WPA/RSN` 行就是 `hostapd` 没按 `/etc/hostapd.conf` 跑。还给了不依赖 iPhone 的办法：Windows 笔记本上 `netsh wlan show networks mode=bssid`，看 `V3s-Open` 的 `Authentication` 是 `Open` 还是 `WPA2-Personal`。

## v3s_enable_mmc1.sh（DTB 原地改法）

`scripts/v3s_enable_mmc1.sh`：在 Ubuntu 上用 `fdtput` 对现有 dtb 原地改 [01](01-mmc1-dtb.md) 的 3 处（改前备份）。和直接换编译好的 dtb 等价；本次实测用的是编译好的 dtb。

## sh 还是 ./

`sh ./xx.sh` 和 `./xx.sh` 都行：前者不用给执行权限，直接用 `sh` 跑；后者要先 `chmod +x xx.sh`，靠文件开头的 `#!/bin/sh` 来跑。不确定有没有给权限就用 `sh ./xx.sh`。
