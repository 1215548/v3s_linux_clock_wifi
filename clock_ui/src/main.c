/* main.c -- v3s_clock_ui v1.9 launcher only.
 * Init (fbdev/evdev, LVGL, fonts, touch), build all screens, 200ms UI poll
 * timer, main loop, SIGINT handling. All screens/logic live in src/.
 * v1.4: touch goes through touch_read_cb (runtime touch_cal.txt),
 * see src/touch_cal.c.
 * v1.6: NO pthreads in the boot path (board evidence 2026-11-30: even an
 * idle pthread_create crashes right after the boot->conn switch -- static
 * glibc + 8MB default thread stack on a 64MB board; see wifi.c). WiFi is
 * driven by a state machine in ui_poll_cb on the main thread only. */
#include "common.h"
#include "wifi.h"
#include "wallpaper.h"
#include "touch_cal.h"
#include "screenshot.h"
#include "dbg.h"
#include "ui_chat.h"
#include "ui_weather.h"
#include "ui_games.h"
#include "ui_audio.h"
#include "audio_config.h"
#include "audio_mixer.h"
#include "audio_mp3.h"   /* v2.18: hidden --play-mp3 child mode */
#include "lv_drivers/display/fbdev.h"
#include "lv_drivers/indev/evdev.h"
#include <string.h>   /* v2.18: strcmp for the --play-mp3 check */
#include <sys/resource.h>

/* v2.0.2: unbind the framebuffer console (fbcon) so kernel printk stops
 * drawing into /dev/fb0. Board 2026-11-30 23:09 (screenshot
 * screenshot_20261130_230043.bmp): during a mode switch / driver reload
 * the screen filled with kernel lines ("[ 809.302588] RTL8723BS:
 * module exit success", "cfg80211: Loaded X.509 cert", "platform
 * regulatory.0: Direct firmware load for regulatory.db failed") -- that
 * is fbcon writing printk into the framebuffer; LVGL only repaints
 * changed areas, so the kernel text stayed until those regions were
 * invalidated. It is NOT the app's own log label (app logs look like
 * "[wifi] ..." / "[cmd] ..."). Unbinding stops the SCREEN output only:
 * kernel.printk is NOT touched, so printk still goes to the serial
 * console the user reads. vtcon numbering can differ, so scan
 * vtcon0..7 for the one whose name contains "frame buffer" and unbind
 * only that one. Best effort: if nothing is found, skip with a log
 * line and change nothing. */
static void fbcon_unbind(void)
{
    int i;
    for (i = 0; i < 8; i++) {
        char name_path[96], bind_path[96], name[128] = "";
        snprintf(name_path, sizeof(name_path), "/sys/class/vtconsole/vtcon%d/name", i);
        FILE *f = fopen(name_path, "r");
        if (!f) continue;
        if (fgets(name, sizeof(name), f)) {
            name[strcspn(name, "\r\n")] = 0;
            if (strstr(name, "frame buffer")) {
                snprintf(bind_path, sizeof(bind_path), "/sys/class/vtconsole/vtcon%d/bind", i);
                FILE *b = fopen(bind_path, "w");
                if (b) {
                    if (fputs("0", b) >= 0) {
                        fclose(b); fclose(f);
                        log_add("fbcon unbound (kernel logs stay on serial only)");
                        return;
                    }
                    log_add("fbcon: write bind failed, leaving console bound");
                    fclose(b);
                } else {
                    log_add("fbcon: cannot open bind file, leaving console bound");
                }
            }
        }
        fclose(f);
    }
    log_add("fbcon bind file not found, skipped");
}

int main(int argc, char **argv)
{
    /* v2.18: hidden MP3 player child mode -- MUST come before any
     * LVGL/fbdev init (the child never touches the display). The UI
     * fork/execs this same binary as `v3s_clock_ui --play-mp3
     * <file> [start_sec]`; audio_mp3_play_file_at() decodes
     * (MP3/minimp3 or AAC/FAAD2 by header sniff, v2.20) and plays
     * via ALSA, then the child exits. start_sec is the progress-bar
     * seek offset (v2.20, optional, default 0). _exit (not return)
     * so the child's copy of the parent's stdio buffers is never
     * flushed twice. test_main.c renames main() to clock_app_main
     * and never passes this argv, so the host tests are unaffected. */
    if ((argc == 3 || argc == 4) &&
        strcmp(argv[1], "--play-mp3") == 0)
        _exit(audio_mp3_play_file_at(argv[2],
                                     argc == 4 ? atol(argv[3]) : 0));
    /* v2.19: shuffle variant -- same hidden-child pattern. Started
     * by launch_nes() when game_audio=1 (music while gaming); loops
     * the dir in shuffled order until SIGTERM. */
    if (argc == 3 && strcmp(argv[1], "--play-mp3-shuffle") == 0)
        _exit(audio_mp3_play_shuffle_dir(argv[2]));
    (void)argc; (void)argv;
    dbg_install_crash_handler();   /* alt-stack [CRASH] handler, main thread */
    TR(0, "main start, v3s_clock_ui " APP_VERSION " (mode switch is a main-thread state machine)");
    /* v1.6: core dump -- user asked for a dump on crash so the board fault
     * can be analysed on Ubuntu. Best effort: never fail startup. */
    {
        struct rlimit rl;
        rl.rlim_cur = RLIM_INFINITY; rl.rlim_max = RLIM_INFINITY;
        if (setrlimit(RLIMIT_CORE, &rl) == 0)
            printf("[core] RLIMIT_CORE = infinity (dumps enabled)\n");
        else
            printf("[core] setrlimit(RLIMIT_CORE) failed: %s\n", strerror(errno));
        fflush(stdout);
        FILE *cf = fopen("/proc/sys/kernel/core_pattern", "r");
        if (cf) {
            char pat[256];
            if (fgets(pat, sizeof(pat), cf)) printf("[core] core_pattern = %s", pat);
            else printf("[core] core_pattern unreadable\n");
            fclose(cf);
        } else {
            printf("[core] cannot read /proc/sys/kernel/core_pattern: %s\n", strerror(errno));
        }
        fflush(stdout);
    }
    signal(SIGINT, on_sigint);
    signal(SIGTERM, on_sigint);
    setenv("TZ", "CST-8", 1); tzset();   /* 北京时间 */
    fbcon_unbind();   /* v2.0.2: stop kernel printk reaching the screen (serial log unaffected) */
    lv_init();
    TR(0, "lv_init done");
    fbdev_init();
    fbdev_dbg_info();
    TR(1, "fbdev_init done");

    static lv_color_t buf1[HOR_RES * 100];
    static lv_disp_draw_buf_t draw_buf;
    lv_disp_draw_buf_init(&draw_buf, buf1, NULL, HOR_RES * 100);
    TR(2, "draw buf init done (HOR_RES*100)");
    static lv_disp_drv_t disp_drv;
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = HOR_RES; disp_drv.ver_res = VER_RES;
    /* v2.3: enable software rotation -- without this, lv_disp_set_rotation
     * only swaps the reported resolution and draw_buf_rotate() never runs
     * (lv_refr.c: draw_buf_rotate is gated on rotated != NONE && sw_rotate),
     * so a portrait screen would draw unrotated into the landscape
     * framebuffer. Rotation is applied per-screen by show() ->
     * orient_apply_rotation(); the driver itself stays 800x480 physical. */
    disp_drv.sw_rotate = 1;
    disp_drv.flush_cb = fbdev_flush; disp_drv.draw_buf = &draw_buf;
    lv_disp_drv_register(&disp_drv);
    TR(3, "display registered, disp=%p", (void *)lv_disp_get_default());

    const char *touch_dev = getenv("LVGL_TOUCH_DEV");
    /* v1.4: evdev_init() FIRST -- it re-opens the compile-time default
     * EVDEV_NAME (/dev/input/event0) inside lv_drivers, which would
     * silently discard the device selected below (v1.3 called it AFTER
     * the selection, so the selection was dead code and touch always
     * read event0 even when the NS2009 is on another eventN). */
    evdev_init();
    TR(4, "evdev_init done");
    char auto_path[32] = "";
    if (touch_dev && evdev_set_file((char *)touch_dev)) printf("touch: %s\n", touch_dev);
    else if (find_touch_device(auto_path, sizeof(auto_path)) && evdev_set_file(auto_path)) printf("touch: %s (from /proc/bus/input/devices)\n", auto_path);
    else {
        int found = 0;
        static const int order[] = {2, 0, 1, 3, 4, 5};
        for (int k = 0; k < 6 && !found; k++) {
            char path[32]; snprintf(path, sizeof(path), "/dev/input/event%d", order[k]);
            if (evdev_set_file(path)) { printf("touch: %s\n", path); snprintf(auto_path, sizeof(auto_path), "%s", path); found = 1; }
        }
        if (!found) printf("touch: no evdev device found, running display-only\n");
    }
    TR(5, "touch device selected: %s", auto_path[0] ? auto_path : (touch_dev ? touch_dev : "(none found)"));
    touch_cal_load();   /* v1.4: read touch_cal.txt BEFORE registering the indev */
    TR(6, "touch_cal_load done, loaded=%d path=%s xmin=%d xmax=%d ymin=%d ymax=%d", g_cal_loaded, g_cal_path[0] ? g_cal_path : "(none)", g_cal_xmin, g_cal_xmax, g_cal_ymin, g_cal_ymax);
    static lv_indev_drv_t indev_drv;
    lv_indev_drv_init(&indev_drv);
    indev_drv.type = LV_INDEV_TYPE_POINTER;
    indev_drv.read_cb = touch_read_cb;   /* v1.4: wraps evdev_read + runtime cal */
    lv_indev_drv_register(&indev_drv);
    TR(7, "indev registered, fonts: gb2312_16=%p gb2312_28=%p montserrat_48=%p",
       (void *)&lv_font_gb2312_16, (void *)&lv_font_gb2312_28, (void *)&lv_font_montserrat_48);

    /* v2.1: load the UI preferences (toast + home time/date position)
     * BEFORE build_time() -- the home layout depends on g_time_pos.
     * toast_init() (below) loads it again, harmlessly. */
    ui_config_load();
    /* v2.17: load the audio config + push it to the mixer BEFORE the
     * first screen shows. A mixer failure only warns (stderr) and sets
     * g_audio_mixer_ok=0 -- startup never blocks on audio; the audio
     * screen shows the mixer status line. */
    audio_config_load();
    g_audio_mixer_ok = (audio_mixer_apply(&g_audio_cfg) == 0);
    if (!g_audio_mixer_ok)
        fprintf(stderr, "[audio] warning: mixer unavailable at startup, audio screen will show 不可用\n");
    /* v2.3: one-time migration of pre-v2.3 wallpaper files onto their
     * _h names (current.truecolor -> current_h.truecolor, ...). Runs
     * BEFORE build_time() reads the CURRENT file, so the first home
     * screen already shows the migrated wallpaper. */
    wp_migrate_stale_cache();
    TR(10, "build_boot()");  build_boot();  TR(10, "build_boot done, scr_boot=%p", (void *)scr_boot);
    TR(11, "build_conn()");  build_conn();  TR(11, "build_conn done, scr_conn=%p", (void *)scr_conn);
    TR(12, "build_time()");  build_time();  TR(12, "build_time done, scr_time=%p time_bg=%p", (void *)scr_time, (void *)g_time_bg);
    TR(13, "build_menu()");  build_menu();  TR(13, "build_menu done, scr_menu=%p", (void *)scr_menu);
    TR(14, "build_net()");   build_net();   TR(14, "build_net done, scr_net=%p", (void *)scr_net);
    TR(15, "build_wp()");    build_wp();    TR(15, "build_wp done");
    TR(16, "build_comms()"); build_comms(); TR(16, "build_comms done");
    TR(17, "build_nes()");   build_nes();   TR(17, "build_nes done");
    TR(18, "build_dev()");   build_dev();   TR(18, "build_dev done");
    TR(19, "build_clock()"); build_clock(); TR(19, "build_clock done");
    /* v2.17: 音频设置屏预建（toast_init 之前，toast 才能给它挂手势）。 */
    TR(19, "build_audio()"); build_audio(); TR(19, "build_audio done, scr_audio=%p", (void *)scr_audio);
    /* v2.18: 咪头测试 + MP3播放屏预建（同上）。 */
    TR(19, "build_rec()"); build_rec(); TR(19, "build_rec done, scr_rec=%p", (void *)scr_rec);
    TR(19, "build_mp3()"); build_mp3(); TR(19, "build_mp3 done, scr_mp3=%p", (void *)scr_mp3);
    /* v2.7: AI 对话屏预建（toast_init 之前，toast 才能给它挂手势）。 */
    TR(19, "ui_chat_build()"); ui_chat_build(); TR(19, "ui_chat_build done, scr_chat=%p", (void *)scr_chat);
    /* v2.11: 天气屏预建（同上，toast_init 之前）。 */
    TR(19, "ui_weather_build()"); ui_weather_build(); TR(19, "ui_weather_build done, scr_wx=%p", (void *)scr_wx);
    /* v2.12: 益智游戏三屏预建（同上，toast_init 之前）。 */
    TR(19, "ui_games_build()"); ui_games_build(); TR(19, "ui_games_build done, scr_games=%p", (void *)scr_games);
    /* v2.1: global toast (lv_layer_top) -- after all screens exist,
     * so it can attach its gesture handler to each of them. */
    TR(19, "toast_init()"); toast_init(); TR(19, "toast_init done");
    TR(20, "all screens built, show(scr_boot)");
    show(scr_boot);
    TR(21, "show(scr_boot) done");
    printf("v3s_clock_ui " APP_VERSION " running on /dev/fb0 800x480, Ctrl-C to quit\n");
    screenshot_startup_log();   /* v2.0.3: screenshot count + /data free space */

    lv_timer_create(ui_poll_cb, 200, NULL);
    TR(22, "lv_timer_create(ui_poll_cb, 200ms) done");
    TR(23, "entering main loop");
    unsigned long iter = 0;
    while (g_running) {
        lv_tick_inc(5);
        if (iter < 2) TR(24, "loop iter %lu: before lv_timer_handler()", iter);
        lv_timer_handler();
        if (iter < 2) TR(25, "loop iter %lu: lv_timer_handler() returned (draw/flush step)", iter);
        iter++;
        usleep(5000);
    }
    TR(26, "main loop exited after %lu iters", iter);
    /* v1.5: exit cleanup -- kill wpa_supplicant + wlan0 down, so the next
     * run (after Ctrl-C / kill, i.e. SIGINT/SIGTERM) does not collide with
     * stale driver state. Best effort; a `kill -9` bypasses this entirely
     * and the next start relies on the reset in wifi_connect_saved_inner. */
    wifi_shutdown();
    free(g_wp_px);
    return 0;
}
