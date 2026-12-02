#!/bin/bash
# V3s 时钟主程序 v1.5 构建脚本
# 用法：./build.sh            # 交叉编译 ARM 静态版 -> ./v3s_clock_ui
#       ./build.sh --host     # 本机 gcc 编译，仅语法/链接检查 -> ./v3s_clock_ui_host
# 依赖：Arm GNU Toolchain 8.3-2019.03（本机 ~/workspace/toolchains/
#       gcc-arm-8.3-2019.03/，gcc 8.3.0 / glibc 2.28）——唯一可用的
#       交叉工具链。Ubuntu 24.04 自带的 arm-linux-gnueabihf-gcc 13.3
#       编出的静态二进制会在板上 pthread_create → __clone3(435) 闪退
#      （内核 5.2.0 不支持 clone3，见 v1.6 分析）；13.3 编的 libcurl
#       静态库也链不上（libcares.a 引用 __isoc23_* 新 glibc 符号）。
#       v2.7 起 AI 对话（libcurl + OpenSSL + c-ares）也必须走 8.3
#       重编的那套（~/workspace/build/v2_7_curl），见 Makefile。
#       本目录已含 lvgl/ + lv_drivers/（8.3）+ lv_font_gb2312_16.c，无需联网。
set -e
cd "$(dirname "$0")"
if [ "$1" = "--host" ]; then
  echo "host build (gcc, syntax/link check only)..."
  make HOST=1 clean all
  mv v3s_clock_ui v3s_clock_ui_host
  file v3s_clock_ui_host
  echo "OK: ./v3s_clock_ui_host (x86_64, do NOT run on the V3s)"
  exit 0
fi
TC="$HOME/workspace/toolchains/gcc-arm-8.3-2019.03/bin"
if [ -x "$TC/arm-linux-gnueabihf-gcc" ]; then
  echo "using Arm GNU Toolchain 8.3-2019.03 from $TC"
  export PATH="$TC:$PATH"
  export CROSS_COMPILE=arm-linux-gnueabihf-
else
  echo "ERROR: old toolchain 8.3 not found at $TC."
  echo "Do NOT fall back to the Ubuntu 13.3 cross compiler (clone3 crash)."
  exit 1
fi
make clean all
# Strip: the Arm GNU Toolchain's own static libs carry .debug_* sections
# (even a trivial -O2 static binary comes out ~5MB with debug_info);
# v1.3 shipped stripped (2.1MB). Strip to match that delivery form.
# v1.5 fix: CROSS_COMPILE is empty when arm-linux-gnueabihf-gcc is found
# on PATH (the toolchain branch above is skipped), so plain `strip`
# would be the x86_64 host strip and fail on the ARM ELF. Pick the ARM
# strip explicitly.
STRIP=""
for _s in arm-linux-gnueabihf-strip arm-none-linux-gnueabihf-strip; do
  if command -v "$_s" >/dev/null 2>&1; then STRIP="$_s"; break; fi
done
if [ -z "$STRIP" ] && [ -n "$CROSS_COMPILE" ] && command -v "${CROSS_COMPILE}strip" >/dev/null 2>&1; then
  STRIP="${CROSS_COMPILE}strip"
fi
# v1.6: keep the unstripped binary for addr2line / core-dump analysis
# (see README "core dump"); the stripped one is what ships to the board.
cp v3s_clock_ui v3s_clock_ui.unstripped
if [ -n "$STRIP" ]; then
  "$STRIP" v3s_clock_ui
else
  echo "WARNING: no ARM strip found, shipping unstripped binary"
fi
file v3s_clock_ui
ls -lh v3s_clock_ui
echo "OK: ./v3s_clock_ui (ARM, static)"
echo "Copy to board, e.g. /usr/bin/v3s_clock_ui, then run ./v3s_clock_ui"
