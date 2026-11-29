#!/bin/bash
# 在 Ubuntu 虚拟机里只编 8723BS 模块，不用重编 zImage。
# 用法：./build_r8723bs.sh [内核源码目录]
#   内核源码目录默认：./v3s_linux_nes/build-project/v3-s_linux_nes/LINUX/New_PI_linux_zero_5_2/linux
#   若目录不存在，脚本会从 GitHub 稀疏克隆（只拉内核那一路，省流量）。
# 关键点：licheepi_zero_defconfig 里本来就有 CONFIG_RTL8723BS=m，
#   所以不用 menuconfig，只要 make modules + modules_install，模块就出来了。
set -e
KDIR="${1:-$PWD/v3s_linux_nes/build-project/v3-s_linux_nes/LINUX/New_PI_linux_zero_5_2/linux}"
if [ ! -d "$KDIR/drivers/staging/rtl8723bs" ]; then
  echo "未找到内核源码，稀疏克隆中（走虚拟机代理）..."
  git clone --depth 1 --branch all-build --filter=blob:none --sparse \
    https://github.com/1215548/v3s_linux_nes.git v3s_linux_nes
  cd v3s_linux_nes
  git sparse-checkout set build-project/v3-s_linux_nes/LINUX/New_PI_linux_zero_5_2/linux
  cd ..
  KDIR="$PWD/v3s_linux_nes/build-project/v3-s_linux_nes/LINUX/New_PI_linux_zero_5_2/linux"
fi
cd "$KDIR"
export ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf-
echo "工具链：$(arm-linux-gnueabihf-gcc --version | head -1)"
make licheepi_zero_defconfig
grep -q '^CONFIG_RTL8723BS=m' .config || { echo "错误：.config 里没有 CONFIG_RTL8723BS=m"; exit 1; }
echo "已确认 CONFIG_RTL8723BS=m，开始编模块（只编模块，不编 zImage）..."
make -j2 modules
KO=$(find . -name r8723bs.ko | head -1)
[ -n "$KO" ] || { echo "错误：没找到 r8723bs.ko"; exit 1; }
echo "编出：$KO"
modinfo "$KO" | grep -E '^(filename|version|depends|vermagic)'
mkdir -p "$PWD/out_8723bs"
cp "$KO" "$PWD/out_8723bs/"
# 顺带把模块依赖也拷出来（若 cfg80211 等是模块，板上也要一起装）
make INSTALL_MOD_PATH="$PWD/out_8723bs/rootfs" modules_install >/dev/null 2>&1 || true
find "$PWD/out_8723bs" -name '*.ko' | sort
echo "完成。out_8723bs/r8723bs.ko 即为要拷到板上的模块。"
echo "注意：5.2 内核配 gcc 13 可能编不过；若报错，先用仓库 arm-nes-linux 里的老版 Linaro 工具链再编。"
