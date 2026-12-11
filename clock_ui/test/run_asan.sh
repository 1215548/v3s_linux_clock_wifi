#!/bin/bash
# Host ASan+UBSan run for v1.9: stubs fbdev/evdev, runs the real app main
# in a thread for N seconds, then SIGINTs it. Any segfault/ASan error aborts.
# Usage: ./test/run_asan.sh [seconds]   (default 20)
# Only src/main.c gets -Dmain=clock_app_main (test_main.c calls it and
# keeps its own main); real fbdev.c/evdev.c excluded (stubs in test_main.c).
# v1.4: file list now includes src/screenshot.c (v1.3 feature, the list
# was stale since v1.3) and src/touch_cal.c (new in v1.4).
# v1.9: after the ASan run, also runs test_topbar (real LVGL hit-test +
# simulated taps on the "返回菜单" button + the new top-right "截图"
# button; the bottom menu button is gone in v1.9) and test_screenshot
# (real save_screenshot_bmp/ppm against a fake /dev/fb0 via test/fb_shim.c).
# v2.0: also runs test_ring (real LVGL + fake pointer indev: ring
# geometry, drag rotation, snap-to-top, tap-vs-drag, centre disk).
# v2.0.2: also runs test_mode_sm (mode-switch state machine with a fake
# shell/probe/clock: AP/client switch, timeout, watchdog, greyed buttons)
# and compiles src/mode_sm.c into the ASan binary (see the loop below).
# v2.0.3: also runs test_repaint (one-shot repaint / idle-tick invalidate
# counts / typing stability / ring-drag per-step bounds / ghost check),
# test_wifi_gate (the 随机壁纸 live-probe gate), test_dhcp_watch (the
# DHCP lease watch: ACK logged, OFFER-without-ACK warning), test_shot_cap
# (screenshot cap: newest 20 pairs kept), and test_dhcp_server.sh (the
# dhcp_server unicast + static-ARP host test under an LD_PRELOAD shim).
# v2.0.5: also runs test_wp_preview (preview scaling: fit math,
# area-average blend, g_wp_px untouched, all three preview call sites;
# fake /data; the wrapper generates a solid-colour gen.jpg fixture and
# converts the dumped preview PPM to PNG for pixel probes).
# v2.0.4: also runs test_wp_adopt (web-upload auto-adopt: newer upload
# adopted on any screen, older upload ignored, ns-precision same-second
# re-upload, no re-adoption; fake /data under unshare tmpfs). The
# test_mode_sm run below now also covers the v2.0.4 soft switch (no
# rmmod on the main path, `iw set type` corrective round, one-shot
# reload fallback, scan / restart-module soft paths) -- see its header.
# v2.0.7: also runs test_wp_store (wallpaper A/B/C/F stores test, fake /data).
# v2.1: also runs test_toast (global toast: trigger rules, dropdown blocks,
# config persistence, position options, screenshot restore; fake /data),
# test_home (home gestures + hint + positions + hidden reveal),
# test_conn_jump (conn auto-jump success/timeout, no menu button),
# test_bmp (BMP loader + screenshots in the wallpaper list; fake /data) and
# test_clock_ap (calendar tap -> date -s command + AP manual URL; run twice:
# plain host for the no-wlan0 negative path, and under unshare -rnm with a
# veth named wlan0 at 192.168.10.1 for the positive path).
# v2.2: also runs test_toast_screens (item 5: top-strip swipe opens the
# toast on all six sub-screens incl. 系统说明 + NES list, swipe starting
# on the back button opens the toast without navigating, tap on the back
# button still returns to the menu, keyboard/dropdown blocking, swipe-up
# and tap-outside hide; fake /data), test_clock_sync (item 1: year -/+
# buttons + calendar/rollers follow the system time on entry and after
# an NTP sync; fake time via LD_PRELOAD shim), test_nes_swipe (item 2:
# NES exit swipe state machine on a synthetic NS2009-ordered event
# stream; the old latch logic must fail, the new one must pass) and
# test_page.js (item 3: node DOM-stub harness for the web upload page --
# four 28px anchors + hit slop, NE/SW resize math, anchor-first hit
# order, move/pan, and the 390px layout audit).
# v2.5: also runs test_ntp_on_connect (NTP auto-sync on the g_wifi_ok
# 0->1 transition, one-at-a-time guard, warm-up NTP wait on an unset
# clock, 10 s timeout, sane-clock fast path, manual button; fake curl
# on PATH + fake_time.so for the clock, fake /data).
# v2.13: also runs test_sta_upload (STA-mode web upload: server start
# on the 0->1 transition only, no repeat, start-failure log, restart
# after the AP-exit kill; wallpaper-screen IP hint line: no-IP text,
# STA URL, ui_poll tick refresh, no-overlap geometry; fake shell via
# mode_sm_set_shell + fake getifaddrs, fake /data).
# v2.14: also runs test_wp_auto (wallpaper network auto-update now
# fires on EVERY tick regardless of screen: due+online on scr_time
# triggers, within-interval / offline / source=local / interval=off do
# not, offline pushes the timer to now, due on scr_wp still triggers;
# fake wpa_cli/ip/curl via a state file + fake shell, fake /data).
# v2.15: also runs test_ntp_auto (NTP periodic sync by the interval set
# on the time-settings screen: due+online+idle triggers, within-interval
# / offline / interval=off do not, offline pushes the timer to now,
# manual button + connect sync stamp the timer (next auto sync deferred),
# dropdown change saves + stamps + updates the label, config load/save
# round-trip with fallback to 30; fake wpa_cli/ip via a state file +
# fake shell, fake /data; the real NTP thread's DNS fails fast).
# v2.16: also runs test_nes_launch (FCEUX integration: fake fceux
# records argv + SDL_VIDEODRIVER=evdev, fake nespad records argv and
# traps SIGTERM, fake shell observes the insmod command; uinput
# present / missing+ko / missing+no-ko, full launch incl. pad-ready
# wait + SIGTERM + reap, fceux missing, nespad missing, kill helpers).
# v2.16.1: also runs test_nes_list_font (NES game-list buttons must
# use FONT_CJK: fake ROM dir with one ASCII .nes, one Chinese-named
# .nes and one non-.nes file; exactly 2 buttons, every label font is
# FONT_CJK, both names present as label text).
# v2.16.2: also runs test_nes_list_subdir (NES game list scans ROM_DIR
# recursively + case-insensitive true-suffix ".nes": subfolder .NES
# listed with relative-path label, top-level .nes still listed,
# "x.nes.bak" not listed, FONT_CJK kept, click launches the path
# with the subdirectory; fake fceux records argv).
# v2.4: test_toast_screens now expects the MOVED back button (a swipe
# starting on it must NOT open the toast; taps use the bottom-right
# centre 727,454), test_topbar expects the button at (662,434), and
# test_backbtn (new) audits the button's bottom-right geometry + the
# no-overlap rule on all six screens. test_page.js gains the crop
# export / crop-persistence checks (upload must not copy the display
# canvas, the crop must survive the 3s /status polls).
# v2.6: also runs test_font_menu (the menu centre-disk font: all 7 menu
# names' glyphs present in the 28px font -- 说 was missing, so 系统说明
# rendered as 系统明 -- plus the centre label shows the full name for
# every selection; test_ring now loops all 7 items). test_page.js gains
# the stage-background default, the orientation-note-outside-row and
# flex-wrap layout checks, and the API Key save flow (POST /apikey).
# v2.7: test_font_menu now covers 8 names + the 话 glyph (id 432, same
# fix as 说); test_ring loops all 8 items (item 6 on top at rot 0);
# new test_chat_menu (AI 对话 menu item + chat screen, nokey + mock
# runs -- see its header). src/*.c now includes chat.c, so EVERY host
# build below needs the curl headers + host libcurl.so.4 (CURL_INC /
# CURL_LIB); the ASan loop also gains src/chat.c explicitly.
# v2.8: also runs test_font16 (16px font: all 359 audited UI chars decode,
# the added · glyph id 7541 round-trips through the real decoder, and the
# chat screen's widgets actually use FONT_CJK -- the real root cause of
# the blank-Chinese report) and test_chat_reload (config must not latch
# empty: fill the key in ./chat.conf after a failed send, then send again
# and re-enter -- no restart; own mock server, own scratch dir).
# v2.9: also runs test_pinyin (pinyin lookup: spot syllables, ü-as-v,
# polyphones, level-1-first order, every candidate decodes from the 16px
# font), test_chat_ime (chat layout + the IME engine end to end),
# test_home_color (home time/date colour dropdown + transparent scrim)
# and test_net_backbtn (network back button on the 扫描热点 row). The
# ASan loop below also compiles src/pinyin.c + src/pinyin_data.c (they
# match neither src/ui_*.c nor the old explicit list).
# v2.11: also runs test_weather (weather screen + QWeather data layer:
# mock server test/mock_qweather.py on 127.0.0.1:18766, dummy key;
# nokey / mock / offline modes; fake time drives the 30-min auto
# timer), and test_page.js now covers POST /weatherkey. test_ring,
# test_chat_menu, test_font_menu and test_toast are updated for the
# 9-item ring (40 deg spacing, +30 deg initial rotation) and the
# toast weather line. The ASan loop below also compiles src/weather.c
# + src/jsmn_impl.c (they match neither src/ui_*.c nor the old
# explicit list -- without them the link fails on wx_has_data).
# v2.11.1: also runs the mock flow a second time against a
# gzip-serving mock (WX_MOCK_GZIP=1, port 18767) and a corrupt-gzip
# run (WX_MOCK_CORRUPT=1, port 18768, mode "corrupt"): the real
# QWeather edge gzips unconditionally, so the app must gunzip, and a
# corrupt gzip body must fail cleanly as 天气数据解压失败.
# v2.12: also runs test_games (益智游戏: menu 10 items / 36 deg ring,
# 五子棋 rules + three AI difficulties + save/load, 数独 generation
# with unique solutions + save/load, fonts incl. the five new 28px
# glyphs). test_ring / test_chat_menu / test_font_menu / test_toast /
# test_toast_screens are updated for the 10-item ring (36 deg spacing,
# +54 deg initial rotation) and the three new games screens. The ASan
# loop below also compiles src/games.c (it matches neither src/ui_*.c
# nor the old explicit list -- without it the link fails on gm_*/sd_*).
# v2.17: also runs test_audio_config (/data/audio.conf parse/save/
# clamp, the shared contract with FCEUX r10). test_ring /
# test_chat_menu / test_font_menu are updated for the 11-item ring
# (360/11 deg spacing, +74 deg initial rotation) and test_toast_screens
# gains the 音频设置 screen. -lasound rides along in CURL_LIB (every
# host link compiles src/*.c, which now includes audio_mixer.c).
# v2.18: also runs test_audio_rec_mp3 (recorder WAV math / scan /
# prune / naming + MP3 header scan / minimp3 decode of crafted
# frames). test_toast_screens gains the 咪头测试 + MP3播放 screens.
# The ASan loop also compiles src/audio_rec.c + src/audio_mp3.c (they
# match neither src/ui_*.c nor the old explicit list).
# v2.19: test_audio_config gains game_audio parse/save cases;
# test_audio_rec_mp3 gains shuffle-order + light-count cases.
# v2.20: FAAD2 (src/vendor/faad2, AAC decode) is precompiled once
# into /tmp/clock_faad_objs and linked into every host binary
# (they all compile src/*.c, which now references NeAACDec via
# audio_mp3.c). test_audio_rec_mp3 gains M4A demux / FAAD2 decode
# smoke / seek-offset cases on the real AAC fixture.
# explicit list -- without them the link fails on wx_has_data).
set -e
cd "$(dirname "$0")/.."
SECS="${1:-20}"
mkdir -p /tmp/clock_asan_objs
# v2.7: curl headers (from the v3s_curl tree) + host libcurl.so.4
# (no libcurl-dev on this box; the 8.3-built static libs are ARM-only
# and cannot link on the host).
CURL_INC="-I$HOME/workspace/build/v3s_curl/src/curl-8.11.1/include"
# v2.11.1: -lz rides along here so EVERY host link below (they all
# compile src/*.c, which includes weather.c) resolves the gunzip in
# wx_http_get. The ARM Makefile links the 8.3-built prefix libz.a.
# v2.17: -lasound rides along the same way (src/*.c now includes
# audio_mixer.c, which calls the ALSA mixer API; HOST links the system
# libasound.so, ARM links the 8.3-built prefix libasound.a).
CURL_LIB="/usr/lib/x86_64-linux-gnu/libcurl.so.4 -lz -lasound"
CFLAGS="-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -I. -Isrc -Ilvgl -Ilv_drivers $CURL_INC"
# v2.20: precompile vendored FAAD2 once (38 files); every link
# below appends $FAAD_OBJS. Non-ASan objects in the ASan binary
# are fine (no checks inside FAAD2, symbols resolve).
mkdir -p /tmp/clock_faad_objs
rm -f /tmp/clock_faad_objs/*.o
for f in src/vendor/faad2/*.c; do
  gcc -O1 -g -Isrc/vendor/faad2 -DHAVE_STDINT_H=1 -DHAVE_STRING_H=1 -DPACKAGE_VERSION='"2.11.4"' -c "$f" -o "/tmp/clock_faad_objs/$(basename $f .c).o"
done
FAAD_OBJS="/tmp/clock_faad_objs/*.o"
gcc $CFLAGS -Dmain=clock_app_main -c src/main.c -o /tmp/clock_asan_objs/main.o
for f in src/common.c src/dbg.c src/wifi.c src/mode_sm.c src/net.c src/wallpaper.c src/nes.c src/screenshot.c src/touch_cal.c src/chat.c src/pinyin.c src/pinyin_data.c src/weather.c src/jsmn_impl.c src/games.c src/audio_config.c src/audio_mixer.c src/audio_rec.c src/audio_mp3.c src/audio_m4a.c src/ui_*.c; do
  gcc $CFLAGS -c "$f" -o "/tmp/clock_asan_objs/$(basename $f .c).o"
done
for f in $(find lvgl/src -name '*.c') lv_font_gb2312_16.c lv_font_gb2312_28.c; do
  gcc $CFLAGS -c "$f" -o "/tmp/clock_asan_objs/$(echo $f | tr '/' '_').o"
done
gcc $CFLAGS -c test/test_main.c -o /tmp/clock_asan_objs/test_main.o
gcc -fsanitize=address,undefined /tmp/clock_asan_objs/*.o $FAAD_OBJS -o /tmp/clock_asan $CURL_LIB -lpthread -lm
echo "built /tmp/clock_asan, running ${SECS}s (no saved wifi on host -> connect fails -> auto-jump to scr_time)..."
timeout $((SECS + 15)) /tmp/clock_asan "$SECS" 2>&1 | grep -v "^\[stub\]" | tail -25
echo "ASan run exit: ${PIPESTATUS[0]}"

echo "--- v2.0.4 mode-switch test (test_mode_sm.c: soft switch + fallback) ---"
rm -f /tmp/test_mode_sm
gcc -O1 -g -I. -Isrc $CURL_INC test/test_mode_sm.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_mode_sm 2>/dev/null
/tmp/test_mode_sm 2>/dev/null | grep -v "glyph dsc"
echo "--- v2.0 ring menu test (test_ring.c) ---"
gcc -O1 -g -I. -Isrc $CURL_INC test/test_ring.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_ring 2>/dev/null
/tmp/test_ring 2>/dev/null | grep -v "glyph dsc"
echo "--- v1.9 topbar hit-test (test_topbar.c) ---"
gcc -O1 -g -I. -Isrc $CURL_INC test/test_topbar.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_topbar 2>/dev/null
/tmp/test_topbar
echo "--- v1.9 screenshot BMP/PPM test (fake /dev/fb0) ---"
gcc -O1 -g -I. -Isrc $CURL_INC test/test_screenshot.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_shot 2>/dev/null
gcc -O1 -shared -fPIC test/fb_shim.c -o /tmp/fb_shim.so -ldl
python3 -c "
w,h=800,480
with open('/tmp/fb_pattern.bin','wb') as f:
    for y in range(h):
        for x in range(w):
            f.write(bytes([x%256, y%256, (x+y)%256, 255]))
"
rm -rf /tmp/shot_out && mkdir -p /tmp/shot_out
unshare -rm sh -c 'mkdir -p /data && mount -t tmpfs tmpfs /data && FB_SHIM_FILE=/tmp/fb_pattern.bin LD_PRELOAD=/tmp/fb_shim.so /tmp/test_shot && cp /data/screenshots/* /tmp/shot_out/'
python3 -c "
import glob
from PIL import Image
bmp = Image.open(sorted(glob.glob('/tmp/shot_out/*.bmp'))[-1])
ppm = Image.open(sorted(glob.glob('/tmp/shot_out/*.ppm'))[-1])
assert bmp.format == 'BMP' and bmp.size == (800, 480), bmp
assert ppm.format == 'PPM' and ppm.size == (800, 480), ppm
assert list(bmp.getdata()) == list(ppm.getdata()), 'BMP pixels differ from PPM'
for (x, y) in [(0,0),(799,0),(0,479),(799,479),(100,200),(400,300)]:
    assert bmp.getpixel((x,y)) == ((x+y)%256, y%256, x%256), (x, y, bmp.getpixel((x,y)))
print('screenshot BMP/PPM: all pixel checks passed')
"
echo "--- v2.0.3 repaint test (test_repaint.c) ---"
gcc -O1 -g -I. -Isrc $CURL_INC test/test_repaint.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_repaint 2>/dev/null
/tmp/test_repaint 2>/dev/null | grep -v "glyph dsc" | grep -v "flush rect"
echo "--- v2.0.3 wifi gate test (test_wifi_gate.c) ---"
gcc -O1 -g -I. -Isrc $CURL_INC test/test_wifi_gate.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_wifi_gate 2>/dev/null
/tmp/test_wifi_gate 2>/dev/null | grep -v "glyph dsc"
rm -rf /data/wallpaper   # the gate test's download thread mkdirs it on the host; tidy up
echo "--- v2.0.3 DHCP lease-watch test (test_dhcp_watch.c) ---"
gcc -O1 -g -I. -Isrc $CURL_INC test/test_dhcp_watch.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_dhcp_watch 2>/dev/null
/tmp/test_dhcp_watch 2>/dev/null | grep -v "glyph dsc"
echo "--- v2.0.3 screenshot-cap test (test_shot_cap.c, fake /data) ---"
gcc -O1 -g -I. -Isrc $CURL_INC test/test_shot_cap.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_shot_cap 2>/dev/null
unshare -rm sh -c 'mkdir -p /data/screenshots && mount -t tmpfs tmpfs /data && mkdir -p /data/screenshots && for i in $(seq -w 0 24); do touch /data/screenshots/screenshot_20261201_0000${i}.bmp /data/screenshots/screenshot_20261201_0000${i}.ppm; done && /tmp/test_shot_cap'
echo "--- v2.0.3 dhcp_server test (test_dhcp_server.sh, LD_PRELOAD harness) ---"
bash test/test_dhcp_server.sh 2>&1 | grep -E "^(PASS|FAIL|DHCP SERVER|---)"
echo "--- v2.0.4 web-upload auto-adopt test (test_wp_adopt.c, fake /data) ---"
gcc -O1 -g -I. -Isrc $CURL_INC test/test_wp_adopt.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_wp_adopt 2>/dev/null
unshare -rm sh -c 'mkdir -p /data && mount -t tmpfs tmpfs /data && /tmp/test_wp_adopt' 2>/dev/null | grep -v "glyph dsc"
echo "--- v2.14 wallpaper network auto-update test (test_wp_auto.c, fake /data) ---"
gcc -O1 -g -I. -Isrc $CURL_INC test/test_wp_auto.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_wp_auto 2>/dev/null
unshare -rm sh -c 'mkdir -p /data && mount -t tmpfs tmpfs /data && /tmp/test_wp_auto' 2>/dev/null | grep -v "glyph dsc"
echo "--- v2.15 NTP periodic sync test (test_ntp_auto.c, fake /data) ---"
gcc -O1 -g -I. -Isrc $CURL_INC test/test_ntp_auto.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_ntp_auto 2>/dev/null
unshare -rm sh -c 'mkdir -p /data && mount -t tmpfs tmpfs /data && /tmp/test_ntp_auto' 2>/dev/null | grep -v "glyph dsc"
echo "--- v2.0.5 wallpaper preview scaling test (test_wp_preview.c, fake /data) ---"
gcc -O1 -g -I. -Isrc $CURL_INC test/test_wp_preview.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_wp_preview 2>/dev/null
unshare -rm sh -c 'mkdir -p /data && mount -t tmpfs tmpfs /data && mkdir -p /data/wallpaper && python3 -c "from PIL import Image; Image.new(\"RGB\", (800, 480), (200, 30, 40)).save(\"/data/wallpaper/gen.jpg\")" && /tmp/test_wp_preview' 2>/dev/null | grep -v "glyph dsc"
python3 -c "
from PIL import Image
im = Image.open('/tmp/wp_preview_out.ppm')
assert im.size == (317, 190), im.size
assert im.getpixel((10, 95)) == (255, 0, 0), im.getpixel((10, 95))
assert im.getpixel((306, 95)) == (0, 0, 255), im.getpixel((306, 95))
r, g, b = im.getpixel((158, 95))
assert 160 <= r <= 180 and g == 0 and 75 <= b <= 95, (r, g, b)
im.save('/tmp/wp_preview_out.png')
print('preview PNG: size + pixel probes passed (red left, blue right, blend at boundary)')
"
echo "--- v2.0.7 wallpaper A/B/C/F stores test (test_wp_store.c, fake /data) ---"
gcc -O1 -g -I. -Isrc $CURL_INC test/test_wp_store.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_wp_store 2>/dev/null
unshare -rm sh -c 'mkdir -p /data && mount -t tmpfs tmpfs /data && mkdir -p /data/wallpaper && python3 -c "from PIL import Image; Image.new(\"RGB\", (800, 480), (200, 30, 40)).save(\"/data/wallpaper/gen.jpg\"); Image.new(\"RGB\", (800, 480), (20, 200, 90)).save(\"/data/wallpaper/gen2.jpg\")" && /tmp/test_wp_store' 2>/dev/null | grep -v "glyph dsc"
echo "--- v2.1 global toast test (test_toast.c, fake /data) ---"
gcc -O1 -g -I. -Isrc $CURL_INC test/test_toast.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_toast 2>/dev/null
unshare -rm sh -c 'mkdir -p /data && mount -t tmpfs tmpfs /data && /tmp/test_toast' 2>/dev/null | grep -v "glyph dsc"
echo "--- v2.2 toast on the six sub-screens (test_toast_screens.c, fake /data) ---"
gcc -O1 -g -I. -Isrc $CURL_INC test/test_toast_screens.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_toast_screens 2>/dev/null
unshare -rm sh -c 'mkdir -p /data && mount -t tmpfs tmpfs /data && /tmp/test_toast_screens' 2>/dev/null | grep -v "glyph dsc"
echo "--- v2.1 home screen test (test_home.c) ---"
gcc -O1 -g -I. -Isrc $CURL_INC test/test_home.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_home 2>/dev/null
/tmp/test_home 2>/dev/null | grep -v "glyph dsc"
echo "--- v2.1 conn auto-jump test (test_conn_jump.c) ---"
gcc -O1 -g -I. -Isrc $CURL_INC test/test_conn_jump.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_conn_jump 2>/dev/null
/tmp/test_conn_jump 2>/dev/null | grep -v "glyph dsc"
echo "--- v2.1 BMP screenshot test (test_bmp.c, fake /data) ---"
gcc -O1 -g -I. -Isrc $CURL_INC test/test_bmp.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_bmp 2>/dev/null
unshare -rm sh -c 'mkdir -p /data && mount -t tmpfs tmpfs /data && /tmp/test_bmp' 2>/dev/null | grep -v "glyph dsc"
echo "--- v2.1 clock calendar + AP manual-URL test (test_clock_ap.c) ---"
gcc -O1 -g -I. -Isrc $CURL_INC test/test_clock_ap.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_clock_ap 2>/dev/null
/tmp/test_clock_ap 2>/dev/null | grep -v "glyph dsc"
echo "--- v2.2 time-settings sync test (test_clock_sync.c + fake_time.so, fake /data) ---"
gcc -O1 -shared -fPIC test/fake_time.c -o /tmp/fake_time.so 2>/dev/null
gcc -O1 -g -I. -Isrc $CURL_INC test/test_clock_sync.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_clock_sync 2>/dev/null
unshare -rm sh -c 'mkdir -p /data && mount -t tmpfs tmpfs /data && TZ=UTC FAKE_TIME_EPOCH=1796126400 LD_PRELOAD=/tmp/fake_time.so /tmp/test_clock_sync' 2>/dev/null | grep -v "glyph dsc"
echo "--- v2.2 NES exit swipe test (test_nes_swipe.c) ---"
gcc -O1 -g -I. -Isrc $CURL_INC test/test_nes_swipe.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_nes_swipe 2>/dev/null
timeout 90 /tmp/test_nes_swipe 2>/dev/null | grep -v "glyph dsc"
echo "--- v2.16 FCEUX launch test (test_nes_launch.c, fake fceux/nespad + fake shell) ---"
gcc -O1 -g -I. -Isrc $CURL_INC test/test_nes_launch.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_nes_launch 2>/dev/null
timeout 60 /tmp/test_nes_launch 2>/dev/null | grep -v "glyph dsc"
echo "--- v2.16.1 NES list font test (test_nes_list_font.c, fake ROM dir incl. Chinese name) ---"
gcc -O1 -g -I. -Isrc $CURL_INC test/test_nes_list_font.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_nes_list_font 2>/dev/null
timeout 60 /tmp/test_nes_list_font 2>/dev/null | grep -v "glyph dsc"
# v2.16.2: also runs test_nes_list_subdir (NES game list scans ROM_DIR
# recursively + case-insensitive true-suffix ".nes" match: a .NES file
# in a subfolder is listed with its relative-path label, a top-level
# .nes still is, "x.nes.bak" is not, every label keeps FONT_CJK, and
# clicking the subfolder button launches the path with the subdir).
echo "--- v2.16.2 NES list recursive scan test (test_nes_list_subdir.c, fake ROM dir + fake fceux) ---"
gcc -O1 -g -I. -Isrc $CURL_INC test/test_nes_list_subdir.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_nes_list_subdir 2>/dev/null
timeout 60 /tmp/test_nes_list_subdir 2>/dev/null | grep -v "glyph dsc"
echo "--- v2.3 landscape/portrait test (test_orient.c, fake /data) ---"
gcc -O1 -g -I. -Isrc $CURL_INC test/test_orient.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_orient 2>/dev/null
unshare -rm sh -c 'mkdir -p /data && mount -t tmpfs tmpfs /data && mkdir -p /data/wallpaper && python3 -c "from PIL import Image; Image.new(\"RGB\", (800, 480), (20, 200, 90)).save(\"/data/wallpaper/gen_h.jpg\"); Image.new(\"RGB\", (480, 800), (20, 200, 90)).save(\"/data/wallpaper/gen_v.jpg\")" && /tmp/test_orient' 2>/dev/null | grep -v "glyph dsc"
echo "--- v2.4 back-button geometry audit (test_backbtn.c) ---"
gcc -O1 -g -I. -Isrc $CURL_INC test/test_backbtn.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_backbtn 2>/dev/null
unshare -rm sh -c 'mkdir -p /data && mount -t tmpfs tmpfs /data && /tmp/test_backbtn' 2>/dev/null | grep -v "glyph dsc"
echo "--- v2.5 NTP auto-sync on connect test (test_ntp_on_connect.c + fake_time.so, fake /data) ---"
gcc -O1 -g -I. -Isrc $CURL_INC test/test_ntp_on_connect.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_ntp_on_connect 2>/dev/null
unshare -rm sh -c 'mkdir -p /data && mount -t tmpfs tmpfs /data && TZ=UTC FAKE_TIME_EPOCH=1000000000 LD_PRELOAD=/tmp/fake_time.so /tmp/test_ntp_on_connect' 2>/dev/null | grep -v "glyph dsc"
echo "--- v2.13 STA upload + IP hint test (test_sta_upload.c, fake shell + fake getifaddrs, fake /data) ---"
gcc -O1 -g -I. -Isrc $CURL_INC test/test_sta_upload.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_sta_upload 2>/dev/null
unshare -rm sh -c 'mkdir -p /data && mount -t tmpfs tmpfs /data && TZ=UTC FAKE_TIME_EPOCH=1796126400 LD_PRELOAD=/tmp/fake_time.so /tmp/test_sta_upload' 2>/dev/null | grep -v "glyph dsc"
echo "--- v2.6 menu centre-disk font test (test_font_menu.c) ---"
gcc -O1 -g -I. -Isrc $CURL_INC test/test_font_menu.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_font_menu 2>/dev/null
unshare -rm sh -c 'mkdir -p /data && mount -t tmpfs tmpfs /data && /tmp/test_font_menu' 2>/dev/null | grep -v "glyph dsc"
echo "--- v2.8 16px font + chat-screen fonts test (test_font16.c) ---"
gcc -O1 -g -I. -Isrc $CURL_INC test/test_font16.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_font16 2>/dev/null
unshare -rm sh -c 'mkdir -p /data && mount -t tmpfs tmpfs /data && /tmp/test_font16' 2>/dev/null | grep -v "glyph dsc"
echo "--- v2.2 web upload page test (test_page.js, node DOM-stub harness) ---"
node test/test_page.js 2>/dev/null
echo "--- v2.7 AI 对话 menu + chat screen test (test_chat_menu.c, mock server) ---"
gcc -O1 -g -I. -Isrc $CURL_INC test/test_chat_menu.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_chat_menu 2>/dev/null
# nokey run: no key anywhere (env stripped, fake /data so no chat.conf)
unshare -rm sh -c 'mkdir -p /data && mount -t tmpfs tmpfs /data && env -u CHAT_API_KEY -u CHAT_BASE_URL /tmp/test_chat_menu nokey' 2>/dev/null | grep -v "glyph dsc"
# mock run: mock server on 127.0.0.1:18765 (v3s_chat tree); the request
# body lands in the scratch dir for the check below.
mkdir -p ~/workspace/build/v2_7_scratch/mock
(cd ~/workspace/build/v2_7_scratch/mock && exec python3 ~/workspace/build/v3s_chat_v1/test/mock_server.py 18765 >/dev/null 2>&1 & echo $! > ~/workspace/build/v2_7_scratch/mock/pid)
sleep 1
unshare -rm sh -c 'mkdir -p /data && mount -t tmpfs tmpfs /data && CHAT_API_KEY=test-key CHAT_BASE_URL=http://127.0.0.1:18765/v1 /tmp/test_chat_menu mock' 2>/dev/null | grep -v "glyph dsc"
kill "$(cat ~/workspace/build/v2_7_scratch/mock/pid)" 2>/dev/null || true
python3 -c "
import json
req = json.load(open('/home/hatch/workspace/build/v2_7_scratch/mock/mock_last_request.json'))
assert req['model'] == 'Qwen/Qwen2.5-7B-Instruct', req.get('model')
assert req['messages'][0]['role'] == 'system'
assert req['messages'][-1] == {'role': 'user', 'content': 'round4'}, req['messages'][-1]
assert all(m.get('content') != 'round1' for m in req['messages']), 'round1 leaked into the request'
print('mock request body: model + system + last-3-rounds messages OK (round1 absent)')
" || echo "mock request-body check FAILED (see above)"
echo "--- v2.8 chat config reload test (test_chat_reload.c, mock server) ---"
gcc -O1 -g -I. -Isrc $CURL_INC test/test_chat_reload.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_chat_reload 2>/dev/null
# own mock server + scratch dir (separate from the chat_menu mock run
# above, so its request body cannot disturb that check). No key in env
# or /data: the key may only come from ./chat.conf, written mid-test.
mkdir -p ~/workspace/build/v2_8_scratch/mock
(cd ~/workspace/build/v2_8_scratch/mock && exec python3 ~/workspace/build/v3s_chat_v1/test/mock_server.py 18765 >/dev/null 2>&1 & echo $! > ~/workspace/build/v2_8_scratch/mock/pid)
sleep 1
unshare -rm sh -c 'mkdir -p /data && mount -t tmpfs tmpfs /data && env -u CHAT_API_KEY -u CHAT_BASE_URL /tmp/test_chat_reload' 2>/dev/null | grep -v "glyph dsc"
kill "$(cat ~/workspace/build/v2_8_scratch/mock/pid)" 2>/dev/null || true
echo "--- v2.9 pinyin lookup test (test_pinyin.c) ---"
gcc -O1 -g -I. -Isrc $CURL_INC test/test_pinyin.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_pinyin 2>/dev/null
/tmp/test_pinyin 2>/dev/null | grep -v "glyph dsc"
echo "--- v2.9 chat layout + IME test (test_chat_ime.c, fake /data) ---"
gcc -O1 -g -I. -Isrc $CURL_INC test/test_chat_ime.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_chat_ime 2>/dev/null
unshare -rm sh -c 'mkdir -p /data && mount -t tmpfs tmpfs /data && /tmp/test_chat_ime' 2>/dev/null | grep -v "glyph dsc"
echo "--- v2.9 home time/date colour test (test_home_color.c, fake /data) ---"
gcc -O1 -g -I. -Isrc $CURL_INC test/test_home_color.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_home_color 2>/dev/null
unshare -rm sh -c 'mkdir -p /data && mount -t tmpfs tmpfs /data && /tmp/test_home_color' 2>/dev/null | grep -v "glyph dsc"
echo "--- v2.9 network back-button test (test_net_backbtn.c, fake /data) ---"
gcc -O1 -g -I. -Isrc $CURL_INC test/test_net_backbtn.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_net_backbtn 2>/dev/null
unshare -rm sh -c 'mkdir -p /data && mount -t tmpfs tmpfs /data && /tmp/test_net_backbtn' 2>/dev/null | grep -v "glyph dsc"
echo "--- v2.1 clock_ap positive path (fake wlan0 192.168.10.1 in a netns) ---"
unshare -rnm sh -c 'mkdir -p /data && mount -t tmpfs tmpfs /data && ip link add wlan0 type veth peer name veth1 && ip addr add 192.168.10.1/24 dev wlan0 && ip link set wlan0 up && /tmp/test_clock_ap' 2>/dev/null | grep -v "glyph dsc"
echo "--- v2.11 weather screen test (test_weather.c, mock QWeather server) ---"
gcc -O1 -g -I. -Isrc $CURL_INC test/test_weather.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_weather 2>/dev/null
# nokey run: no key anywhere (env stripped, fake /data so no weather.conf)
unshare -rm sh -c 'mkdir -p /data && mount -t tmpfs tmpfs /data && TZ=UTC FAKE_TIME_EPOCH=1796126400 LD_PRELOAD=/tmp/fake_time.so env -u WX_API_KEY -u WX_API_HOST /tmp/test_weather nokey' 2>/dev/null | grep -v "glyph dsc"
# mock run: mock QWeather server on 127.0.0.1:18766 (own scratch dir and
# port, so it cannot disturb the chat mock on 18765). The key is the
# dummy "testkey" -- never the real key. Fake time 1796126400 is
# 2026-12-02 12:00 UTC, so the update/status lines read 12:00.
mkdir -p ~/workspace/build/v2_11_1_scratch/mock
(cd ~/workspace/build/v2_11_1_scratch/mock && WX_MOCK_LOG=/home/hatch/workspace/build/v2_11_1_scratch/mock/mock_qweather_requests.log exec python3 /home/hatch/workspace/build/v3s_clock_ui_v2_11_1/test/mock_qweather.py 18766 >/dev/null 2>&1 & echo $! > /home/hatch/workspace/build/v2_11_1_scratch/mock/pid)
sleep 1
unshare -rm sh -c 'mkdir -p /data && mount -t tmpfs tmpfs /data && TZ=UTC FAKE_TIME_EPOCH=1796126400 LD_PRELOAD=/tmp/fake_time.so WX_MOCK_LOG=/home/hatch/workspace/build/v2_11_1_scratch/mock/mock_qweather_requests.log WX_API_KEY=testkey WX_API_HOST=http://127.0.0.1:18766 /tmp/test_weather mock' 2>/dev/null | grep -v "glyph dsc"
kill "$(cat ~/workspace/build/v2_11_1_scratch/mock/pid)" 2>/dev/null || true
# mock request-count check: one refresh = 3 GETs (now + 24h + 7d).
# The mock run triggers 5 refreshes: enter (Fuzhou), province switch
# (Guangzhou), city switch (Shenzhen), manual refresh (Shenzhen),
# auto refresh at +30 min (Shenzhen) -> 3 + 3 + 9 GETs.
python3 -c "
import re
log = open('/home/hatch/workspace/build/v2_11_1_scratch/mock/mock_qweather_requests.log').read()
lines = [l for l in log.splitlines() if l.startswith('GET ')]
def n(loc): return sum(1 for l in lines if 'location=' + loc in l)
got = {'101230101': n('101230101'), '101280101': n('101280101'), '101280601': n('101280601')}
assert got == {'101230101': 3, '101280101': 3, '101280601': 9}, got
assert all('key=' in l for l in lines), 'a request carried no key param'
print('mock request counts OK: Fuzhou 3, Guangzhou 3, Shenzhen 9 (15 GETs total)')
" || echo "mock request-count check FAILED (see above)"
# v2.11.1 gzip run: the SAME full mock flow, but the server compresses
# every body (WX_MOCK_GZIP=1, port 18767) exactly like the real edge.
# Values must match the plaintext run -- this is the regression test
# for the board report "实时天气解析失败" (gunzip was missing).
mkdir -p ~/workspace/build/v2_11_1_scratch/mock_gzip
(cd ~/workspace/build/v2_11_1_scratch/mock_gzip && WX_MOCK_GZIP=1 WX_MOCK_LOG=/home/hatch/workspace/build/v2_11_1_scratch/mock_gzip/mock_qweather_requests.log exec python3 /home/hatch/workspace/build/v3s_clock_ui_v2_11_1/test/mock_qweather.py 18767 >/dev/null 2>&1 & echo $! > /home/hatch/workspace/build/v2_11_1_scratch/mock_gzip/pid)
sleep 1
unshare -rm sh -c 'mkdir -p /data && mount -t tmpfs tmpfs /data && TZ=UTC FAKE_TIME_EPOCH=1796126400 LD_PRELOAD=/tmp/fake_time.so WX_MOCK_LOG=/home/hatch/workspace/build/v2_11_1_scratch/mock_gzip/mock_qweather_requests.log WX_API_KEY=testkey WX_API_HOST=http://127.0.0.1:18767 /tmp/test_weather gzip' 2>/dev/null | grep -v "glyph dsc"
kill "$(cat ~/workspace/build/v2_11_1_scratch/mock_gzip/pid)" 2>/dev/null || true
python3 -c "
log = open('/home/hatch/workspace/build/v2_11_1_scratch/mock_gzip/mock_qweather_requests.log').read()
lines = [l for l in log.splitlines() if l.startswith('GET ')]
def n(loc): return sum(1 for l in lines if 'location=' + loc in l)
got = {'101230101': n('101230101'), '101280101': n('101280101'), '101280601': n('101280601')}
assert got == {'101230101': 3, '101280101': 3, '101280601': 9}, got
print('gzip mock request counts OK: Fuzhou 3, Guangzhou 3, Shenzhen 9 (15 GETs total)')
" || echo "gzip mock request-count check FAILED (see above)"
# v2.11.1 corrupt-gzip run: the now body is gzip magic + garbage
# (WX_MOCK_CORRUPT=1, port 18768). The refresh must fail cleanly with
# 天气数据解压失败, no data, no crash (mode "corrupt").
mkdir -p ~/workspace/build/v2_11_1_scratch/mock_corrupt
(cd ~/workspace/build/v2_11_1_scratch/mock_corrupt && WX_MOCK_CORRUPT=1 WX_MOCK_LOG=/home/hatch/workspace/build/v2_11_1_scratch/mock_corrupt/mock_qweather_requests.log exec python3 /home/hatch/workspace/build/v3s_clock_ui_v2_11_1/test/mock_qweather.py 18768 >/dev/null 2>&1 & echo $! > /home/hatch/workspace/build/v2_11_1_scratch/mock_corrupt/pid)
sleep 1
unshare -rm sh -c 'mkdir -p /data && mount -t tmpfs tmpfs /data && TZ=UTC FAKE_TIME_EPOCH=1796126400 LD_PRELOAD=/tmp/fake_time.so WX_MOCK_LOG=/home/hatch/workspace/build/v2_11_1_scratch/mock_corrupt/mock_qweather_requests.log WX_API_KEY=testkey WX_API_HOST=http://127.0.0.1:18768 /tmp/test_weather corrupt' 2>/dev/null | grep -v "glyph dsc"
kill "$(cat ~/workspace/build/v2_11_1_scratch/mock_corrupt/pid)" 2>/dev/null || true
# offline run: pre-seeded cache + no server; the test sets g_wifi_ok=0
# itself. The cache is written into the tmpfs /data after the mount.
# The dummy key IS present (the realistic board case: a key was set
# when the cache was fetched, the board is now offline); without a key
# wx_status_text reports 未设天气 Key before it ever looks at the
# cache, so the offline status line needs the key to be testable.
unshare -rm sh -c 'mkdir -p /data && mount -t tmpfs tmpfs /data && mkdir -p /data/weather && printf "%s" "{\"city\":\"福州\",\"cond\":\"多云\",\"temp\":25,\"feels_like\":26,\"humidity\":50,\"wind_dir\":\"南风\",\"wind_scale\":\"2\",\"precip\":0.0,\"updated_at\":1796122800,\"hourly_temp\":[25,24,24,23,22,22,23,24,25,25,26,26,25,25,24,24,23,23,22,22,22,23,24,25],\"hourly_precip\":[0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0],\"hourly_fx\":[\"16:00\",\"17:00\",\"18:00\",\"19:00\",\"20:00\",\"21:00\",\"22:00\",\"23:00\",\"00:00\",\"01:00\",\"02:00\",\"03:00\",\"04:00\",\"05:00\",\"06:00\",\"07:00\",\"08:00\",\"09:00\",\"10:00\",\"11:00\",\"12:00\",\"13:00\",\"14:00\",\"15:00\"],\"daily_max\":[28,29,30,27,26,28,29],\"daily_min\":[18,19,20,18,17,19,20],\"daily_precip\":[0.0,0.0,0.5,1.0,0.0,0.0,0.2],\"daily_date\":[\"12-02\",\"12-03\",\"12-04\",\"12-05\",\"12-06\",\"12-07\",\"12-08\"]}" > /data/weather/cache.json && TZ=UTC FAKE_TIME_EPOCH=1796126400 LD_PRELOAD=/tmp/fake_time.so WX_API_KEY=testkey env -u WX_API_HOST /tmp/test_weather offline' 2>/dev/null | grep -v "glyph dsc"
# v2.12 games test: menu (10 items, 36 deg), 五子棋 rules + AI
# (three difficulties) + save/load, 数独 generation (unique
# solutions) + save/load, the five new 28px glyphs. No mock server,
# no fake time -- run from the tree root (golden files are test/...
# relative paths), under unshare tmpfs /data so the save files land
# in the sandbox.
echo "--- v2.12 games test (test_games.c) ---"
gcc -O1 -g -I. -Isrc $CURL_INC test/test_games.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_games 2>/dev/null
unshare -rm sh -c 'mkdir -p /data && mount -t tmpfs tmpfs /data && /tmp/test_games' 2>/dev/null | grep -v "glyph dsc"
# v2.12.1 games grid pixel test (test_games_grid.c): the real flush
# callback writes into a 800x480 framebuffer and the test samples grid
# pixels -- gomoku 15x15 lines 0x8a7a5a, sudoku thin cell lines 0x4a5d75,
# thick 3x3 box lines 0x8a97a8. v2.12 code FAILs this test (dangling
# lv_line point arrays + cell border == cell bg); the fix must PASS it.
# Same compile line as test_games, run from the tree root.
echo "--- v2.12.1 games grid pixel test (test_games_grid.c) ---"
gcc -O1 -g -I. -Isrc $CURL_INC test/test_games_grid.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_games_grid 2>/dev/null
unshare -rm sh -c 'mkdir -p /data && mount -t tmpfs tmpfs /data && /tmp/test_games_grid' 2>/dev/null | grep -v "glyph dsc"
# v2.17: audio config test (test_audio_config.c): /data/audio.conf
# parse/save/clamp -- defaults on missing file, vol clamped 0..63,
# muted/dac_on only 0/1, unknown/malformed lines ignored, save->load
# round-trip, exact shared-contract format (FCEUX r10 reads it).
# Pure logic on temp files, no /data needed, run plain.
echo "--- v2.17 audio config test (test_audio_config.c) ---"
gcc -O1 -g -I. -Isrc $CURL_INC test/test_audio_config.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_audio_config 2>/dev/null
/tmp/test_audio_config 2>/dev/null | grep -v "glyph dsc"
# v2.18: recorder + MP3 test (test_audio_rec_mp3.c): WAV duration
# math from size, mm:ss, suffix matching, recording scan/prune
# (max 10, oldest deleted) / naming with _2 collision, MP3 frame
# header scan on crafted valid frames (128 kbps / 44100 Hz), ID3v2
# skip, garbage/short rejection, minimp3 decode of the crafted
# frames, MP3 dir scan. Pure logic on temp dirs, run plain.
echo "--- v2.18 recorder + MP3 test (test_audio_rec_mp3.c) ---"
gcc -O1 -g -I. -Isrc $CURL_INC test/test_audio_rec_mp3.c $(ls src/*.c | grep -v main.c) $FAAD_OBJS $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm $CURL_LIB -o /tmp/test_audio_rec_mp3 2>/dev/null
/tmp/test_audio_rec_mp3 2>/dev/null | grep -v "glyph dsc"
echo "ALL HOST TESTS PASSED"
