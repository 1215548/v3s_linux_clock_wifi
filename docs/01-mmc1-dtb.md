# 01 — MMC1 开启：给 TF-WiFi-8723BS 腾出 SDIO 槽

日期：2026-11-29。板子：Lichee Pi Zero（V3s）+ Zero Dock，800×480 LCD，NS2009 触摸，内核 5.2.0-licheepi-zero+，TF 卡 `mmcblk0`（p1 128M FAT16，放 dtb/zImage；p2 14.7G ext4，挂为 `/`）。

## 问题

TF-WiFi-8723BS 是 TF 卡形状的 SDIO 模块，只用 WiFi、不用蓝牙，必须插 Dock 上多出的 TF 槽（MMC1），启动卡留在核心板槽（MMC0）。USB 读卡器接电脑没用：读卡器是 mass-storage 桥，不透传 SDIO CMD52/53。

板上初查只有 mmc0：`dmesg | grep mmc` 只见 `SC16G 14.8 GiB`，`ls /sys/class/mmc_host/` 只有 `mmc0`，`cat /proc/device-tree/model` 是 `Lichee Pi Zero`，`ls /sys/class/net/` 只有 `lo`。设备树里 `mmc@1c10000`（MMC1）存在但是 `status = "disabled"`，没有 `broken-cd`、`bus-width`、`vmmc-supply`。

## 改了哪 3 处（`dtb/`）

只改这 3 处，其他（800×480 LCD、NS2009 触摸、串口、I2C）一个字没动。dtc 1.7.0 编回并反编译核对过。

1. `model`：`Lichee Pi Zero` → `Lichee Pi Zero with Dock`
2. `mmc@1c10000`（MMC1）：
   - `status = "disabled"` → `"okay"`
   - 补 `broken-cd;`（Dock 的 MMC1 槽没有卡检测脚，照 mmc0 的写法）
   - 补 `bus-width = <4>;`
   - 补 `vmmc-supply = <0xa>;`（即 `&reg_vcc3v3`，和 mmc0 一样）
   - `pinctrl-0` 本来就是 mmc1-pins（PG0~PG5），不用动
3. `leds`：补 `status = "disabled";`

文件：`dtb/sun8i-v3s-licheepi-zero-with-800x480-lcd.dtb`（13,594 字节，sha256 `4bb01dbd2b1e5cf4af3fe7d3dc9b44976085c560e916d11eebd79f7616ab16d0`），同目录有改后反编译的 `.dts` 和原 README。

## 为什么禁 leds

三颗灯占 PG0/PG1/PG2，和 MMC1 的 PG0~PG5 引脚冲突；`gpio-keys` 的三个按键占 PG3/PG4/PG5，同样冲突。WiFi 和这三颗灯/三个按键不能共存。开机自启的 LED 程序在 `/etc/init.d/S99Led`（第 2 行 `/usr/create_by_E/led &`），DTB 禁掉 leds 后它会在串口刷 `No such file or directory`。处理办法见 `tools/led_fix/`：修正版 `led.c` 启动时检查三条 brightness 路径都不存在就静默退出（`led_app`，424,280 字节 ARM 静态版）。也可以把灯移到空闲引脚——用户未选这条路。

另一条路在 `scripts/v3s_enable_mmc1.sh`：在 Ubuntu 上用 `fdtput` 对现有 dtb 原地改同样的 3 处（改前备份），和直接换编译好的 dtb 等价；本次实测用的是编译好的 dtb。

## 安装

1. BOOT 盘里把旧的 `sun8i-v3s-licheepi-zero-with-800x480-lcd.dtb` 改名备份。
2. 把新 dtb 拷进 BOOT 盘，文件名保持原样不变。zImage 不用换。
3. TF 卡插回 V3s，断电重启。

## 板上核实（2026-11-29 20:02–20:04，已通过）

- `cat /proc/device-tree/model` = `Lichee Pi Zero with Dock`
- `sunxi-mmc 1c10000.mmc: initialized`；`mmc1: new high speed SDIO card at address 0001`
- `ls /sys/class/mmc_host/` = `mmc0 mmc1`；`ls /sys/bus/sdio/devices/` = `mmc1:0001:1`
- SDIO 身份：vendor `0x024c`（Realtek），device `0xb723`（8723BS）
- 一条警告：`pin PG3 already requested by 1c10000.mmc; cannot claim for …`——gpio-keys PG3/4/5 让给 MMC1，那三个按键失效，不影响 WiFi。

## 踩过的坑

- 板上 `mount -t vfat /dev/mmcblk0p1` 反复报 `Invalid argument`，`blkid` 无输出：p1 是 128M FAT16，dtb/zImage 在 p1 上，`ls /` 看到的是已挂为 `/` 的 p2。改 dtb 要在 Windows / Ubuntu 上操作 BOOT 分区，不要在板上 mount p1。
- 正确的 find 写法是 `find / -name "*.dtb"`，`find *.dtb` 是把模式当路径。
- 活动 dtb 是定制的 800×480 LCD 版，绝不能用原厂 Dock dtb 整包替换。
