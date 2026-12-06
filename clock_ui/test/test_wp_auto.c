/* Host test for v2.14 -- wallpaper network auto-update must fire in the
 * BACKGROUND, not only on the wallpaper screen.
 * Board report 2026-12-06 (v2.13): network up, source=网络, interval=5
 * 分钟, but the wallpaper never changed on its own -- only entering the
 * wallpaper settings page downloaded + applied one.
 *
 * THE GAP: in v2.13 the auto-update check lived ONLY inside the scr_wp
 * branch of ui_poll_cb, so it ran only while the wallpaper screen was
 * showing. ui_poll_cb dispatches on the active screen and each branch
 * ends in return; on scr_time (home) the check never executed, so the
 * 5-minute interval never fired in the background. v2.14 moves the
 * check to the every-tick section next to wx_auto_due(), with all the
 * old guards unchanged (source=网络 + interval set + worker idle +
 * WiFi up, cached flag first, live probe if 0; offline stamps the
 * timer and retries next interval).
 *
 * Method: real LVGL + real app code, fake wpa_cli / ip / curl on PATH
 * (a temp dir whose scripts read a state file: "up" = COMPLETED + IP,
 * "down" = DISCONNECTED + no IP -- same trick as test_wifi_gate.c),
 * fake shell via mode_sm_set_shell (so the STA server ensure on the
 * 0->1 transition is a no-op), fake /data under unshare tmpfs.
 * ui_poll_cb is called directly (single calls after priming; the
 * priming poll3() consumes the boot_started no-op + the 0->1
 * transition). The active screen is scr_time for cases 1-5 (proves
 * screen-independence) and scr_wp for case 6.
 *   0. prime: wifi ok, warmed=1 (warm-up thread skipped), source=本地,
 *      interval=关闭 -- nothing must fire.
 *   1. due + online + on scr_time: source=网络, interval=5, auto_last
 *      6 min ago -> trigger: g_wp_random_apply==1, g_wp_auto_last
 *      stamped to now, g_worker_busy==1, fake curl really ran, status
 *      says 自动更新：正在下载随机壁纸...
 *   2. within interval: auto_last 4 min ago -> no trigger, auto_last
 *      unchanged, no curl.
 *   3. offline: auto_last 6 min ago, g_wifi_ok=0, live down -> no
 *      trigger, no curl, but auto_last IS pushed to now (retry next
 *      interval, not a tight loop).
 *   4. source=本地, otherwise as 1 -> no trigger.
 *   5. interval=关闭, otherwise as 1 -> no trigger.
 *   6. due + online + on scr_wp -> still triggers (the move must not
 *      break the on-screen path).
 * Build: gcc -O1 -g -I. -Isrc test/test_wp_auto.c [all src .c except
 *        main.c] [all lvgl .c] lv_drivers/indev/evdev.c
 *        lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm
 * Exit 0 = all checks pass. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include "common.h"
#include "wallpaper.h"
#include "mode_sm.h"

static int failures = 0;
#define CHECK(cond, msg) do { \
    if (cond) printf("PASS: %s\n", msg); \
    else { printf("FAIL: %s\n", msg); failures++; } \
} while (0)

static lv_color_t buf1[800 * 100];
static void dummy_flush(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *color_p)
{
    (void)drv; (void)area; (void)color_p;
    lv_disp_flush_ready(drv);
}
static lv_point_t stage_pt = {0, 0};
static lv_indev_state_t stage_state = LV_INDEV_STATE_REL;
static void fake_read(lv_indev_drv_t *drv, lv_indev_data_t *data)
{
    (void)drv;
    data->point = stage_pt;
    data->state = stage_state;
}

static void write_file(const char *path, const char *content)
{
    FILE *f = fopen(path, "w");
    if (f) { fputs(content, f); fclose(f); }
}

/* fake shell: pretend wallpaper_server is already running, so the STA
 * server ensure on the 0->1 transition returns at once (no `sleep 1`,
 * no mkdir of /www on the host root). */
static int fake_shell(const char *cmd)
{
    (void)cmd;
    return 0;
}

static void set_wifi_ok(int v)
{
    pthread_mutex_lock(&g_lock); g_wifi_ok = v; pthread_mutex_unlock(&g_lock);
}
static void set_warmed(int v)
{
    pthread_mutex_lock(&g_lock); g_wp_warmed = v; pthread_mutex_unlock(&g_lock);
}
static void set_auto(int src_net, int mins, long last)
{
    pthread_mutex_lock(&g_lock);
    g_wp_source_net = src_net;
    g_wp_auto_min = mins;
    g_wp_auto_last = last;
    g_wp_random_apply = 0;
    g_worker_busy = 0;
    pthread_mutex_unlock(&g_lock);
}
static long get_auto_last(void)
{
    long v;
    pthread_mutex_lock(&g_lock); v = g_wp_auto_last; pthread_mutex_unlock(&g_lock);
    return v;
}
static int get_random_apply(void)
{
    int v;
    pthread_mutex_lock(&g_lock); v = g_wp_random_apply; pthread_mutex_unlock(&g_lock);
    return v;
}
static int get_busy(void)
{
    int v;
    pthread_mutex_lock(&g_lock); v = g_worker_busy; pthread_mutex_unlock(&g_lock);
    return v;
}
/* wait up to ms for the fake curl marker to appear (the download thread
 * runs curl first thing after mkdir + the /usr/bin/curl check) */
static int wait_marker(int ms)
{
    int waited = 0;
    while (access("/tmp/fakebin/curl_ran", F_OK) != 0 && waited < ms) {
        usleep(10000); waited += 10;
    }
    return access("/tmp/fakebin/curl_ran", F_OK) == 0;
}
static void poll1(void) { ui_poll_cb(NULL); }
static void poll3(void) { ui_poll_cb(NULL); ui_poll_cb(NULL); ui_poll_cb(NULL); }

int main(void)
{
    /* fake wpa_cli / ip / curl on PATH, driven by a state file */
    system("mkdir -p /tmp/fakebin");
    write_file("/tmp/fakebin/wpa_cli",
        "#!/bin/sh\n"
        "if [ \"$(cat /tmp/fakebin/state 2>/dev/null)\" = \"up\" ]; then\n"
        "  echo \"wpa_state=COMPLETED\"\n"
        "  echo \"ssid=iPhone 13\"\n"
        "else\n"
        "  echo \"wpa_state=DISCONNECTED\"\n"
        "  echo \"ssid=\"\n"
        "fi\n");
    write_file("/tmp/fakebin/ip",
        "#!/bin/sh\n"
        "if [ \"$(cat /tmp/fakebin/state 2>/dev/null)\" = \"up\" ]; then\n"
        "  echo \"    inet 172.20.10.2/28 brd 172.20.10.15 scope global wlan0\"\n"
        "fi\n");
    write_file("/tmp/fakebin/curl",
        "#!/bin/sh\n"
        "touch /tmp/fakebin/curl_ran\n"   /* marker: the download really started */
        "sleep 2\n"
        "exit 0\n");
    system("chmod +x /tmp/fakebin/wpa_cli /tmp/fakebin/ip /tmp/fakebin/curl");
    setenv("PATH", "/tmp/fakebin:/usr/bin:/bin", 1);
    mode_sm_set_shell(fake_shell);

    system("mkdir -p /data/wallpaper");
    lv_init();
    static lv_disp_draw_buf_t draw_buf;
    lv_disp_draw_buf_init(&draw_buf, buf1, NULL, 800 * 100);
    static lv_disp_drv_t disp_drv;
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = 800; disp_drv.ver_res = 480;
    disp_drv.flush_cb = dummy_flush; disp_drv.draw_buf = &draw_buf;
    lv_disp_drv_register(&disp_drv);
    static lv_indev_drv_t indev_drv;
    lv_indev_drv_init(&indev_drv);
    indev_drv.type = LV_INDEV_TYPE_POINTER;
    indev_drv.read_cb = fake_read;
    lv_indev_drv_register(&indev_drv);

    /* seed CURRENT so the scr_time branch's mtime check has a file */
    {
        static unsigned char blk[65536];
        memset(blk, 0x11, sizeof blk);
        FILE *f = fopen(WALLPAPER_CURRENT, "wb");
        size_t left = WALLPAPER_SIZE;
        while (f && left > 0) {
            size_t n = left > sizeof blk ? sizeof blk : left;
            if (fwrite(blk, 1, n, f) != n) break;
            left -= n;
        }
        if (f) fclose(f);
    }
    build_boot(); build_conn(); build_time(); build_menu();
    build_net(); build_wp(); build_comms(); build_nes();
    build_dev(); build_clock();
    lv_scr_load(scr_time);

    /* ---- 0. prime: wifi ok, warmed (warm-up skipped), source=本地,
     * interval=关闭 -- consumes the boot_started no-op + the 0->1
     * transition (NTP thread + server ensure, both harmless here). */
    write_file("/tmp/fakebin/state", "up");
    unlink("/tmp/fakebin/curl_ran");
    set_wifi_ok(1);
    set_warmed(1);
    set_auto(0, 0, time(NULL));
    poll3();
    CHECK(get_busy() == 0, "prime: nothing started (source=local, interval off)");
    CHECK(access("/tmp/fakebin/curl_ran", F_OK) != 0, "prime: curl never ran");
    sleep(1);   /* let the priming NTP thread settle out of the way */

    /* ---- 1. due + online + on scr_time: MUST trigger ---- */
    {
        long before = time(NULL);
        set_auto(1, 5, before - 360);   /* 6 min ago, interval 5 */
        unlink("/tmp/fakebin/curl_ran");
        poll1();
        long after = time(NULL);
        long stamped = get_auto_last();
        CHECK(get_random_apply() == 1, "case1/due-on-time: g_wp_random_apply==1 (apply mode)");
        CHECK(stamped >= before && stamped <= after + 1,
              "case1/due-on-time: g_wp_auto_last stamped to now");
        CHECK(get_busy() == 1, "case1/due-on-time: worker busy=1 (thread started)");
        CHECK(strstr(lv_label_get_text(g_wp_status), "自动更新：正在下载随机壁纸") != NULL,
              "case1/due-on-time: status says 自动更新：正在下载随机壁纸...");
        CHECK(wait_marker(3000), "case1/due-on-time: curl actually ran (download started)");
        sleep(3);   /* let the detached download thread finish + clear busy */
        CHECK(get_busy() == 0, "case1/due-on-time: worker idle again after thread exit");
    }

    /* ---- 2. within interval: must NOT trigger ---- */
    {
        long last = time(NULL) - 240;   /* 4 min ago, interval 5 */
        set_auto(1, 5, last);
        unlink("/tmp/fakebin/curl_ran");
        poll1();
        usleep(300 * 1000);   /* give a stray thread time to show itself */
        CHECK(get_random_apply() == 0, "case2/within-interval: no apply flag");
        CHECK(get_busy() == 0, "case2/within-interval: worker stays idle");
        CHECK(access("/tmp/fakebin/curl_ran", F_OK) != 0, "case2/within-interval: curl never ran");
        CHECK(get_auto_last() == last, "case2/within-interval: g_wp_auto_last unchanged");
    }

    /* ---- 3. offline: must NOT trigger, but timer IS pushed ---- */
    {
        write_file("/tmp/fakebin/state", "down");
        long before = time(NULL);
        set_auto(1, 5, before - 360);
        set_wifi_ok(0);
        unlink("/tmp/fakebin/curl_ran");
        poll1();
        long after = time(NULL);
        long stamped = get_auto_last();
        CHECK(get_random_apply() == 0, "case3/offline: no apply flag");
        CHECK(get_busy() == 0, "case3/offline: worker stays idle");
        CHECK(access("/tmp/fakebin/curl_ran", F_OK) != 0, "case3/offline: curl never ran");
        CHECK(stamped >= before && stamped <= after + 1,
              "case3/offline: g_wp_auto_last pushed to now (retry next interval)");
        /* offline must not heal the flag either */
        pthread_mutex_lock(&g_lock);
        int still0 = g_wifi_ok;
        pthread_mutex_unlock(&g_lock);
        CHECK(still0 == 0, "case3/offline: g_wifi_ok stays 0 (no false heal)");
        write_file("/tmp/fakebin/state", "up");
        set_wifi_ok(1);
    }

    /* ---- 4. source=本地: must NOT trigger ---- */
    {
        long last = time(NULL) - 360;
        set_auto(0, 5, last);
        unlink("/tmp/fakebin/curl_ran");
        poll1();
        usleep(300 * 1000);
        CHECK(get_random_apply() == 0, "case4/source-local: no apply flag");
        CHECK(get_busy() == 0, "case4/source-local: worker stays idle");
        CHECK(access("/tmp/fakebin/curl_ran", F_OK) != 0, "case4/source-local: curl never ran");
        CHECK(get_auto_last() == last, "case4/source-local: g_wp_auto_last unchanged");
    }

    /* ---- 5. interval=关闭: must NOT trigger ---- */
    {
        long last = time(NULL) - 360;
        set_auto(1, 0, last);
        unlink("/tmp/fakebin/curl_ran");
        poll1();
        usleep(300 * 1000);
        CHECK(get_random_apply() == 0, "case5/interval-off: no apply flag");
        CHECK(get_busy() == 0, "case5/interval-off: worker stays idle");
        CHECK(access("/tmp/fakebin/curl_ran", F_OK) != 0, "case5/interval-off: curl never ran");
        CHECK(get_auto_last() == last, "case5/interval-off: g_wp_auto_last unchanged");
    }

    /* ---- 6. due + online + on scr_wp: still triggers ---- */
    {
        lv_scr_load(scr_wp);
        poll1();   /* one tick on the new screen (entry detection only) */
        long before = time(NULL);
        set_auto(1, 5, before - 360);
        unlink("/tmp/fakebin/curl_ran");
        poll1();
        long after = time(NULL);
        long stamped = get_auto_last();
        CHECK(get_random_apply() == 1, "case6/due-on-wp: g_wp_random_apply==1");
        CHECK(stamped >= before && stamped <= after + 1,
              "case6/due-on-wp: g_wp_auto_last stamped to now");
        CHECK(get_busy() == 1, "case6/due-on-wp: worker busy=1 (thread started)");
        CHECK(wait_marker(3000), "case6/due-on-wp: curl actually ran");
        sleep(3);
        CHECK(get_busy() == 0, "case6/due-on-wp: worker idle again after thread exit");
    }

    printf(failures ? "WP_AUTO TEST: %d FAILURES\n" : "WP_AUTO TEST: all checks passed\n", failures);
    return failures ? 1 : 0;
}
