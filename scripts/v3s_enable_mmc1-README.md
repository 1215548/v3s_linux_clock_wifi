# V3s 开 MMC1：让 TF-WiFi 8723BS 被认到

## 问题

TF-WiFi 8723BS 插在 Lichee Pi Zero Dock 的 MMC1 槽上，板上 `dmesg` 只有 mmc0、
没有 mmc1，`ls /sys/class/mmc_host/` 只有 `mmc0`，`cat /proc/device-tree/model`
显示 `Lichee Pi Zero`——用的 dtb 是 Zero 版，里面 `mmc@1c10000` 是
`status = "disabled"`，MMC1 控制器根本没初始化。

板上 `mount -t vfat /dev/mmcblk0p1` 又报 `Invalid argument`（内核有 vfat、
`blkid` 没输出、`dmesg` 也没报错），所以 p1 启动分区在板上挂不上，
dtb 换不掉。

## 办法

`v3s_enable_mmc1.sh` 在 Ubuntu 虚拟机上做三件事：

1. **先列出 p1 里的文件**——mount 能挂就 `ls`，挂不上改走 `mtools`
   直接读分区（这就是板上 mount 失败时的绕法）。
2. **原地打补丁，不换整个 dtb**——把你现有 dtb 里和 Dock 版不同的三处改掉：
   - `mmc1`：`status="okay"` + `broken-cd` + `bus-width=<4>` + `vmmc-supply=<&reg_vcc3v3>`
   - `leds`：`status="disabled"`（三颗灯占 PG0~2，和 MMC1 引脚冲突）
   - `model` 后面追加 ` with Dock`（定制版原有的标识保留）

   不换整个 dtb 是故意的：**不要拿标准版 `sun8i-v3s-licheepi-zero-dock.dtb`
   去替换你的定制版 `sun8i-v3s-licheepi-zero-with-800x480-lcd.dtb`，那样
   800x480 屏的配置就丢了。**脚本只改你选中的那个 dtb 文件本身，
   屏幕、触摸、串口一个字不动。p1 里有多个 dtb 时会列出来让你选，
   一般选带 `800x480-lcd` 的那个（U-Boot 就是按这个名字加载的）。
   改之前先备份。
3. **核对后写回 p1**，写不回去就报错停下，不会把坏 dtb 写进卡里。

补丁内容已用主线内核 v5.10 的 `sun8i-v3s-licheepi-zero.dts` /
`sun8i-v3s-licheepi-zero-dock.dts` 逐项核对过，并在一张合成的启动卡镜像上
全流程实测通过（列文件 → 找 dtb → 备份 → 打补丁 → 核对 → 写回 →
重新读出验证：model、mmc1 status、bus-width、vmmc-supply、leds 全对），
重复跑第二次也没问题。

## 用法

```bash
sudo apt install device-tree-compiler mtools dosfstools

# TF 卡插到虚拟机上，先确认盘符（别写错盘）
lsblk -f

# 整盘操作，例如 /dev/sdb
sudo ./v3s_enable_mmc1.sh /dev/sdb

# 或者对一张卡的镜像文件操作（不用 sudo）
./v3s_enable_mmc1.sh /path/to/card.img
```

脚本会先让你输入 `YES` 确认盘符，错盘不会直接写。

## 跑完之后

1. 安全弹出 TF 卡，插回 V3s，断电重启。
2. 板上跑 `cat /proc/device-tree/model`，应该带上 `with Dock`
   （定制版原有的 800x480-lcd 字样会保留在文件名里，model 后面追加）。
3. 再跑 `dmesg | grep -i mmc`，应该出现 `sunxi-mmc 1c10000.mmc`
   和 `mmc1: new high speed SDIO card`。
4. 再跑 `ls /sys/class/net/`，应该出现 `wlan0`，然后按 8723BS 的
   驱动/固件步骤（`r8723bs.ko` + `rtl8723bs_nic.bin`）连 WiFi。

如果 model 还是 `Lichee Pi Zero`，说明 U-Boot 没用 p1 里这个 dtb，
检查 `boot.scr` / `extlinux.conf` 里加载的 dtb 文件名。

## 另外：`find` 的正确写法

```bash
find / -name "*.dtb" 2>/dev/null
```

`find *.dtb` 是把 `*.dtb` 当路径，当前目录下没有就报错。
但就算写对了，在板上也找不到 dtb——它在没挂上的 p1 里，
`find /` 只搜得到 p2 根文件系统。
