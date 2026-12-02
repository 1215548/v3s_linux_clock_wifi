#!/bin/sh
# V3s 时钟主程序 v1.5 -- 板上安装脚本（在板子上跑）
# 用法：把 v3s_clock_ui、touch_cal.txt（如果有）和本脚本传到板上同一目录，sh install.sh
# 做：装二进制到 /usr/bin，装 touch_cal.txt 到 /usr/bin（v1.4 触摸校准用），
#     建 /data/wallpaper，可选装开机自启 S99clockui
set -e
BIN_DIR=$(dirname "$0")
cp "$BIN_DIR/v3s_clock_ui" /usr/bin/v3s_clock_ui
chmod +x /usr/bin/v3s_clock_ui
mkdir -p /data/wallpaper
echo "installed: /usr/bin/v3s_clock_ui"
if [ -f "$BIN_DIR/touch_cal.txt" ]; then
  cp "$BIN_DIR/touch_cal.txt" /usr/bin/touch_cal.txt
  echo "installed: /usr/bin/touch_cal.txt (touch calibration)"
  cat /usr/bin/touch_cal.txt
else
  echo "note: no touch_cal.txt next to install.sh -- touch will run uncalibrated (0..4095)."
  echo "  copy the touch_cal.txt from the lvgl_demo_input directory to /usr/bin/ and restart."
fi
echo "run: v3s_clock_ui   (exit InfoNES first, both use /dev/fb0)"
if [ -f "$BIN_DIR/S99clockui" ]; then
  cp "$BIN_DIR/S99clockui" /etc/init.d/S99clockui
  chmod +x /etc/init.d/S99clockui
  echo "autostart installed: /etc/init.d/S99clockui"
fi
