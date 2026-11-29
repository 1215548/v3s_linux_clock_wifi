# 04 — WiFi 热点（AP）：hostapd、驱动 bug 与 pertid 补丁

日期：2026-11-29。承接 [03](03-wifi-client.md)：客户端已通，iPhone 热点和 ChinaNet 都能连，只有 H3C 不行。

## 能不能开热点

`iw list | grep -A 8 "Supported interface modes"`：

```
Supported interface modes:
 * IBSS
 * managed
 * AP
 * monitor
```

`AP` 在里面，硬件/驱动支持开热点。一张卡一次只能做一件事：AP 和客户端不能同时用，开热点前要先停 `wpa_supplicant`。

## hostapd：从源码编（`tools/hostapd/`）

板上原来没有 `hostapd`。仓库里的是 hostapd 2.10 + libnl 3.7.0，同 wpa_supplicant 的编法（Stretch glibc 2.24 sysroot，`CONFIG_TLS=internal`、`CONFIG_CRYPTO=internal`、`CONFIG_DRIVER_NL80211=y`、`CONFIG_LIBNL32=y`，DPP 关掉，WPA3/SAE 不在内）。

- `hostapd` 704,904 字节，`hostapd_cli` 46,560 字节，NEEDED 只有 `libpthread.so.0`、`librt.so.1`、`libc.so.6`，libnl 静态链接，最高 GLIBC_2.15，无 libssl/libdbus
- 默认配置（`tools/hostapd/hostapd.conf.example`）：`ssid=V3s-AP`，`hw_mode=g`，信道 6，`wpa=2`，`wpa_passphrase=12345678`，WPA2-PSK
- 安装：`cp hostapd hostapd_cli /usr/sbin/`，`chmod +x`，`cp hostapd.conf.example /etc/hostapd.conf`

## 调过的配置问题（都不是根因）

1. **TKIP → CCMP**：原模板 `wpa_pairwise=TKIP`，现代手机（尤其 iPhone）握手时直接拒绝，报“密码不正确”，驱动日志 `ap recv deauth reason code(15)`（4 次握手超时）。改成 `wpa_pairwise=CCMP`、`rsn_pairwise=CCMP` 后仍不行。
2. **WMM**：`wmm_enabled=0` 改成 `1`，仍不行。
3. **开放 AP 测试**：`wpa=0` 的配置，手机上仍带锁、仍要输密码。重启板子后锁消失，但无密码也连不上。
4. **`auth_algs=1` 不是问题**：`1` 是开放式认证，WPA2 和无密码都用它；`2` 是 WEP 时代的共享密钥认证，不用改。

## 根因：驱动 bug（已核实）

用户提供的两篇帖子，核实后与本轮症状对得上：

- 哇酷论坛 `t_5034.html`（荔枝派 Zero + rtl8723，AP 模式可搜索但无法连接）：AP 能搜到，`wpa=0` 无密码能连，`wpa=2/3` 都连不上，日志先装上 AES 密钥，然后 `ap recv disassoc reason code(3)`。
- 该帖 2023-08-12 的回复：内核错误是 `r8723bs.ko` 模块驱动的 bug，见 Armbian 帖子 `RTL8723BS in AP mode gets kernel errors`（topic 12542）。修复是在 `drivers/staging/rtl8723bs/os_dep/ioctl_cfg80211.c` 的 `rtw_cfg80211_indicate_sta_assoc` 里加 `sinfo.pertid = 0;` 再重编。

原理：`sinfo` 结构没初始化干净，`pertid` 里是垃圾值，传给 `cfg80211_new_sta` 后内核认不出这个客户端，`assoc` 根本完成不了，有密码没密码都一样。本轮无密码也连不上，正好对上这个根因（哇酷那篇说无密码能连，可能是他那版内核/客户端不一样，iPhone 比安卓严得多）。

补丁文件：`patches/rtl8723bs-pertid.patch`：

```diff
 	sinfo.filled = 0;
+	sinfo.pertid = 0;
 	sinfo.assoc_req_ies = pmgmt_frame + WLAN_HDR_A3_LEN + ie_offset;
 	cfg80211_new_sta(ndev, GetAddr2Ptr(pmgmt_frame), &sinfo, GFP_ATOMIC);
```

打补丁重编（在 Ubuntu 内核树里，见 [02](02-rtl8723bs-driver.md) 的那个目录）：

```bash
cd "LINUX/New_PI_linux_zero_5_2/linux"
sed -i '/sinfo.filled = 0;/a\        sinfo.pertid = 0;' drivers/staging/rtl8723bs/os_dep/ioctl_cfg80211.c
grep -n -A 2 "sinfo.filled = 0" drivers/staging/rtl8723bs/os_dep/ioctl_cfg80211.c
make ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- modules -j4
```

编好后把新的 `drivers/staging/rtl8723bs/r8723bs.ko` 传到板上 `/ko_path/` 覆盖旧的，重启驱动再试。

**保留意见**：Armbian 那篇里有人按这个补丁改了，说“问题还在，问题一定在别处”。所以这个补丁不一定 100% 包好，但它是目前唯一对得上号的已知修复，值得一试。**打了补丁的 .ko 还没有在板上实测过**，见 README 的“未验证”一节。

## 参考链接

- https://whycan.com/t_5034.html
- https://forum.armbian.com/topic/12542-rtl8723bs-in-ap-mode-gets-kernel-errors/
