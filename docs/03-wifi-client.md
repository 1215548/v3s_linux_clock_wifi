# 03 — WiFi 客户端：iw、wpa_supplicant、连上路由器与手机热点

日期：2026-11-29。承接 [02](02-rtl8723bs-driver.md)：`wlan0` 已出现，MAC `0c:cf:89:32:c3:7e`。

## iw（`tools/iw/`）

板上原来没有 `iw`。`tools/iw/` 里是 Debian Stretch 的 `iw` 4.9-0.1 armhf + libnl 3.2.27-2：`iw` 126,280 字节，只需要 GLIBC_2.4/2.7（板子 glibc 2.25），`libnl-3.so.200`、`libnl-genl-3.so.200` 拷到 `/lib/`，`iw` 拷到 `/usr/bin/iw` 并 `chmod +x`。`.200` 是共享库的 SONAME/ABI 版本后缀，不是格式。板上没有 `ldconfig`，不用管，`/lib` 是默认搜索路径。

核实（2026-11-29 20:44–20:45）：

```
iw dev
# phy#0, Interface wlan0, ifindex 2, addr 0c:cf:89:32:c3:7e, type managed, txpower 12.00 dBm

iw dev wlan0 scan
# SSIDs: TP-LINK_2CFF, Tenda_540EE0, ChinaNet-b66b
```

## wpa_supplicant：从源码编，不用 Debian 二进制（`tools/wpa_supplicant/`）

板上原来没有 `wpa_supplicant`，WPA2-PSK 路由器必须靠它做 4 次握手，`iw` 只能连开放网络。Debian Stretch 的 `wpasupplicant` 2.4 二进制不能用：它要 `libssl.so.1.0.2`、`libdbus-1.so.3`、`libpcsclite.so.1`，libdbus 又要 `libsystemd.so.0`，依赖链太重。

仓库里的是从源码编的最小版，wpa_supplicant 2.10 + libnl 3.7.0，`arm-linux-gnueabihf-gcc` 13.3，Debian Stretch（glibc 2.24）sysroot：

- 配置：`CONFIG_TLS=internal`、`CONFIG_CRYPTO=internal`、`CONFIG_INTERNAL_LIBTOMMATH=y`、`CONFIG_DRIVER_NL80211=y`、`CONFIG_LIBNL32=y`；dbus / PC/SC / WEXT / 有线驱动关掉
- 故意关掉（内部加密没有 ECC 后端）：SAE（WPA3）、EAP-PWD、DPP。WPA2-PSK、开放网络、EAP-TLS/PEAP/TTLS 能用
- 构建教训：先对本机 glibc 2.39 编的那版要 GLIBC_2.34/2.38，板上 2.25 跑不起来；改用 Buster sysroot 后 `fcntl@GLIBC_2.28` 又卡住，最后用 Stretch（glibc 2.24）sysroot 才过；`flex`/`bison` 缺失、`-lpthread` 要走 `EXTRALIBS`
- 核实：`wpa_supplicant` 1,361,112 字节，NEEDED 只有 `librt.so.1`、`libdl.so.2`、`libpthread.so.0`、`libc.so.6`，libnl 静态链接，最高 GLIBC_2.15（板子 2.25 能跑），无 libssl/libdbus。`wpa_cli` 76,728 字节，`wpa_passphrase` 34,576 字节。未在板上预先跑过 qemu，本机无法跑 ARM 二进制——板上第一次跑就是实测

安装：

```bash
cp wpa_supplicant wpa_cli /usr/sbin/
cp wpa_passphrase /usr/bin/
chmod +x /usr/sbin/wpa_supplicant /usr/sbin/wpa_cli /usr/bin/wpa_passphrase
```

配置（`/etc/wpa_supplicant.conf`，`ctrl_interface` 这一行不能少，否则 `wpa_cli` 报 `Failed to connect to non-global ctrl_ifname: wlan0`）：

```
ctrl_interface=/var/run/wpa_supplicant
network={
    ssid="你的WiFi名"
    psk="你的WiFi密码"
}
```

连接：

```bash
ip link set wlan0 up
wpa_supplicant -B -i wlan0 -c /etc/wpa_supplicant.conf
wpa_cli -i wlan0 status        # 看 wpa_state=COMPLETED
udhcpc -i wlan0 -n -q -t 3
ip addr show wlan0
ping 8.8.8.8
```

`rfkill: Cannot open RFKILL control device` 是正常的：板上没有 rfkill 设备，`wpa_supplicant` 启动时试着打开它，打不开就报一句，继续跑，和连不上没关系。

## .off 的教训（重要）

板上 `/etc/init.d/rcS` 跑的是 `/etc/init.d/S??*`，只要文件名以 `S99` 开头，不管后面是 `.off` 还是什么，都会被执行。`S99wifi.off`、`S99Led.off` 都禁不掉。要禁就改成不以 `S` 开头的名字（如 `wifi.off`），或移出 `/etc/init.d/`。

旧版 `S99wifi` 的另一个坑：`udhcpc -i wlan0` 不加参数会一直 `sending discover`，启动卡住不出 `#` 提示符，`Ctrl+C` 也停不掉。修正版（`scripts/S99wifi`，见 [06](06-scripts.md)）改成 `udhcpc -i wlan0 -n -q -t 3`，并加了 `stop` 处理（先下线再 `rmmod r8723bs`，避开 [02](02-rtl8723bs-driver.md) 的关机 data-error 循环）。

## 连不上的那台路由器：H3C NX30PRO（SSID Tenda_540EE0）

现象：`wpa_supplicant` 启动后循环：

```
RTL8723BS: start auth
RTL8723BS: auth success, start assoc
RTL8723BS: rtw_set_802_11_connect(wlan0)  fw_state = 0x00000008
```

`auth` 能过，`assoc` 没回音，一直重试。排查过程（都试过，均无效）：

- 配置文件一度缺 `psk=` 和结尾 `}`，补全后仍一样
- 路由器改成 `11b/11g/11n`（原来是 Wi-Fi 6 / 802.11ax，2.4 GHz 信道 5，WPA2-个人）
- 频宽改 `20M`，信道改固定 `6`（原来 AUTO），功率从 `穿墙` 改 `标准`
- `OFDMA`、`TWT`、`MU-MIMO` 三个本来就没勾；`PMF` 在 H3C 这页上没有开关
- `rtw_ht_enable=0 rtw_power_mgnt=0`（关 HT 和省电）

结论：H3C NX30PRO 的 beacon 里还带 Wi-Fi 6 的 HE 信息，`b+g+n` 模式也没去掉，老的 staging 驱动解析不过。不是密码问题（assoc 在握手之前），也不是频段问题（2.4G 没错）。

## 连上的两个

- **iPhone 13 热点**（2.4G，须开“最大兼容性”，否则默认 5G，8723BS 根本扫不到）：`assoc success`，`send eapol packet`，`set pairwise key … type:AES`，`set group key … type:AES`，握手完成。`ping 8.8.8.8`：52 发 44 收，15% 丢包，平均 201ms；`ping www.baidu.com`：25 发 25 收，0 丢包，平均 42ms。8.8.8.8 的延迟/丢包是出国线路问题，不是 WiFi 问题。
- **ChinaNet-b66b**：`wpa_cli status` 显示 `bssid=e0:ef:02:7d:5e:43`，`freq=2462`（信道 11），`ssid=ChinaNet-b66b`，`pairwise_cipher=CCMP`，`group_cipher=CCMP`，`key_mgmt=WPA2-PSK`，`wpa_state=COMPLETED`，`address=0c:cf:89:32:c3:7e`。

卡、驱动、固件都没问题，只有 H3C 那台不兼容。
