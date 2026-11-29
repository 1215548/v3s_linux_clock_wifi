# 02 — RTL8723BS 驱动与固件：从 MMC1 到 wlan0

日期：2026-11-29。内核 5.2.0-licheepi-zero+。承接 [01](01-mmc1-dtb.md)：MMC1 已认到 SDIO 卡，但板上既无 `r8723bs.ko`，也无 `/lib/firmware/rtlwifi/`，`ls /sys/class/net/` 只有 `lo`。

## 关键发现：不用改配置

`licheepi_zero_defconfig` 本来就有：

```
CONFIG_STAGING=y
CONFIG_RTL8723BS=m
```

当初编 `zImage` 时驱动是选了 M 的，只是模块没装进根文件系统（`make modules_install` 那步没做）。所以不用 `menuconfig`，不用重编 `zImage`，只编模块、装模块 + 装固件就行。`drivers/staging/` 是内核 staging（孵化）区，5.2 上它是唯一的 8723BS 驱动。

另：该 defconfig 里 `CONFIG_IKCONFIG` 是关闭的，板上没有 `/proc/config.gz`。

## .ko 文件：本仓库不含

**注意：`r8723bs.ko` 不在本仓库里。** 它是在用户的 Ubuntu 虚拟机内核树里编出来的，不在本机上，无法随仓库一起校验。位置与实测值：

- Ubuntu 路径：`LINUX/New_PI_linux_zero_5_2/linux/drivers/staging/rtl8723bs/r8723bs.ko`
- 大小 683.2 KB，`drivers/build_r8723bs.sh` 是一键编模块的脚本（先确认 `CONFIG_RTL8723BS=m`，再 `make modules`；5.2 内核配 gcc 13 可能编不过，脚本注释里写了改用仓库 `arm-nes-linux` 里的老版 Linaro 工具链再编）
- 板上目标路径：`/lib/modules/5.2.0-licheepi-zero+/kernel/drivers/staging/rtl8723bs/r8723bs.ko`，或用户实际用的短路径 `/ko_path/r8723bs.ko`

## 固件：本仓库含（`firmware/rtlwifi/`）

固件不在内核树里：`.ko` 是驱动源码编出来的，`rtl8723bs_nic.bin` 是 Realtek 芯片微码，来自官方 `linux-firmware` 仓库，运行时由 `request_firmware()` 从 `/lib/firmware/rtlwifi/` 加载。

| 文件 | 大小 | sha256（已核对，与 linux-firmware 一致） |
|---|---|---|
| `rtl8723bs_nic.bin`（必需） | 32,108 | `a52b5a7be4841b4b2839eddf5122b3300a3610866abe4bb3c3c9e444c8ab7969` |
| `rtl8723bs_wowlan.bin`（备用） | 26,398 | `534f6c4ad8a8068f7888db7af83408f0d2ef04e5d4fc8514e07522a4b0bab3a7` |

官方地址：`https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/plain/rtlwifi/rtl8723bs_nic.bin`（`_wowlan.bin` 同理）。

板上装固件：`mkdir -p /lib/firmware/rtlwifi/`（板上原来连 `/lib/firmware` 都没有，`mkdir` 不加 `-p` 会报 `No such file or directory`），再把两个 bin 拷进去。

## 加载顺序（实测）

```bash
insmod /ko_path/cfg80211.ko   # 依赖，先装；已加载时会报 File exists，不用管
insmod /ko_path/r8723bs.ko
```

`insmod` 不解析依赖：只装 `r8723bs.ko` 会报一堆 `Unknown symbol cfg80211_* / wiphy_* / ieee80211_* (err -2)`，`insmod: can't insert … unknown symbol`。`modprobe` 会解析依赖，但板上走的是 `/ko_path` 手动 `insmod`。

成功日志（2026-11-29 20:36）：

```
RTL8723BS: module init start
rtl8723bs v4.3.5.5_12290.20140916_BTCOEX20140507-4E40
RTL8723BS: rtw_ndev_init(wlan0)
RTL8723BS: module init ret =0
```

`ls /sys/class/net/` = `lo wlan0`；`ip link show wlan0`：MAC `0c:cf:89:32:c3:7e`，mtu 1500，DOWN。`ip link set wlan0 up` 触发 `rtl8723bs: acquire FW from file:rtlwifi/rtl8723bs_nic.bin`——固件位置正确。

## 常见报错

- `Invalid module format` / `version magic mismatch`：模块不是用同一份 `.config` + 同一工具链编的，重新用 `drivers/build_r8723bs.sh` 编。
- `Direct firmware load failed`：固件没放对位置，确认 `/lib/firmware/rtlwifi/rtl8723bs_nic.bin` 存在且 32,108 字节。
- 仍无 `wlan0`：`dmesg | grep -i 8723`。

## 关机注意

`reboot` 时驱动停 SDIO 卡不干净，会刷 `sunxi-mmc 1c10000.mmc: data error, sending stop command` 循环。关机前先 `ip link set wlan0 down; rmmod r8723bs`，或直接断电。见 [06](06-scripts.md) 的 `safe_reboot.sh`。
