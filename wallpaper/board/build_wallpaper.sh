#!/bin/bash
# 在 Ubuntu 上编壁纸版 LVGL 程序（交叉编译，ARM 静态版）
# 用法：把本目录和 v3s_lvgl_demo 放在同一级，./build_wallpaper.sh
# 产物：v3s_lvgl_demo/lvgl_demo（改名后传板子，见 README）
set -e
cd "$(dirname "$0")"
DEMO_DIR="../v3s_lvgl_demo"
if [ ! -d "$DEMO_DIR" ]; then
  echo "找不到 $DEMO_DIR：先解压 v3s_lvgl_demo_offline.zip"
  exit 1
fi
cp "$DEMO_DIR/main.c" "$DEMO_DIR/main.c.bak" 2>/dev/null || true
cp main_wallpaper.c "$DEMO_DIR/main.c"
(cd "$DEMO_DIR" && ./build.sh)
cp "$DEMO_DIR/lvgl_demo" ./lvgl_demo_wallpaper
cp "$DEMO_DIR/main.c.bak" "$DEMO_DIR/main.c" 2>/dev/null || true
echo "OK: ./lvgl_demo_wallpaper (ARM, static)"
file ./lvgl_demo_wallpaper
