# 改好的 dtb：开 MMC1，屏和触摸不动

## 来源
你贴的那份反编译 DTS，只改了 3 处，其他（800x480 LCD、NS2009 触摸、
串口、I2C、网口）一个字没动。已用 dtc 1.7.0 编回 dtb 并反编译核对过。

## 改了哪 3 处
1. `model`：`Lichee Pi Zero` → `Lichee Pi Zero with Dock`
2. `mmc@1c10000`（MMC1，TF-WiFi 槽）：
   - `status = "disabled"` → `"okay"`
   - 补 `broken-cd;`（Dock 的 MMC1 槽没有卡检测脚，照 mmc0 的写法）
   - 补 `bus-width = <4>;`
   - 补 `vmmc-supply = <0xa>;`（即 `&reg_vcc3v3`，和 mmc0 一样）
   - `pinctrl-0` 本来就是 `<0xb>`（mmc1-pins，PG0~PG5），不用动
3. `leds`：补 `status = "disabled";`
   三颗灯占 PG0/PG1/PG2，和 MMC1 的 PG0~PG5 引脚冲突，不禁掉 MMC1 起不来。

## 核对结果（fdtget / dtc 反编译）
- model: `Lichee Pi Zero with Dock`
- mmc1 status: `okay`，bus-width: `4`，vmmc-supply: `10`（0xa）
- leds status: `disabled`
- 屏（lcd-controller / panel `urt,umsh-8596md-t`）、触摸（`ns2009@48`）都在
- dtc 编译只有警告（反编译 DTS 固有的 phandle 警告，原 dtb 也一样），无错误
- 文件：`sun8i-v3s-licheepi-zero-with-800x480-lcd.dtb`，14K
  sha256: `4bb01dbd2b1e5cf4af3fe7d3dc9b44976085c560e916d11eebd79f7616ab16d0`

## 怎么用
1. BOOT（I:）盘里先把旧的 `sun8i-v3s-licheepi-zero-with-800x480-lcd.dtb`
   改名备份（你图里带 `#` 的就是以前的备份，照那个办法就行）。
2. 把这个新 dtb 拷进 BOOT 盘，文件名保持原样不变。
3. TF 卡插回 V3s，断电重启。zImage 不用换。
4. 板上核对：
   ```
   cat /proc/device-tree/model
   # 应为 Lichee Pi Zero with Dock
   dmesg | grep -i mmc
   # 应出现 sunxi-mmc 1c10000.mmc 和 mmc1: new high speed SDIO card
   ls /sys/class/net/
   # 应出现 wlan0
   ```

## 如果重启后 model 还是旧的
说明 U-Boot 没用 BOOT 盘里这个 dtb，检查 boot.scr / extlinux.conf
里加载的 dtb 文件名是不是这个。

## 如果出了 wlan0 但连不上 WiFi
那是下一步驱动/固件的事：`r8723bs.ko` + `/lib/firmware/rtlwifi/rtl8723bs_nic.bin`，
不是 dtb 的问题。
