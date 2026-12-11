/* Host test for v2.15 -- NTP periodic sync by the interval set in the
 * time-settings screen.
 * Board report 2026-12-07 (v2.14): the clock ran several seconds fast
 * overnight -- the user suspected NTP had no update cycle. Verified in
 * the v2.14 tree: NTP had exactly three one-shot triggers (boot state
 * machine, g_wifi_ok 0->1, manual button) and NO periodic call. The
 * board has no RTC, so after the one connect-time sync the clock
 * free-ran and drift accumulated. v2.15 adds an interval dropdown
 * (关闭/15分钟/30分钟/1小时/2小时, default 30) on the time-settings
 * screen, persists it in /data/ntp.conf, and fires ntp_try_once_async()
 * from the every-tick section of ui_poll_cb when due + online + idle.
 * A manual sync and the connect sync both stamp the timer, so the next
 * automatic sync is one full interval away (same semantics as the
 * weather auto-refresh).
 *
 * Method: real LVGL + real app code, fake wpa_cli / ip on PATH (a temp
 * dir whose scripts read a state file: "up" = COMPLETED + IP, "down" =
 * DISCONNECTED + no IP -- same trick as test_wifi_gate.c), fake shell
 * via mode_sm_set_shell (so the STA server ensure on the 0->1
 * transition is a no-op), fake /data under unshare tmpfs. The NTP
 * thread runs its real DNS (hardcoded 114.114.114.114:53, fails fast
 * in the sandbox -- same as test_ntp_on_connect), so the observable
 * for "an attempt really started" is the "ntp: trying ..." log line;
 * the periodic trigger itself is observable synchronously via the
 * "ntp: periodic sync (interval %dm)" log line + the g_ntp_last stamp.
 * ui_poll_cb is called directly (single calls after priming; the
 * priming poll3() consumes the boot_started no-op + the 0->1
 * transition). The active screen is scr_time throughout (proves the
 * periodic check is screen-independent).
 *   0. prime: wifi ok, warmed=1 (warm-up skipped), source=本地,
 *      interval=关闭 (wallpaper), NTP interval=30, last=now -- the
 *      0->1 transition stamps g_ntp_last and logs the connect sync.
 *   1. due + online + idle: last 60 min ago, interval 30 -> trigger:
 *      periodic log count +1, g_ntp_last stamped to now, an NTP
 *      attempt really started ("ntp: trying" count +1).
 *   2. within interval: last 10 min ago -> no trigger, last unchanged,
 *      no new attempt.
 *   3. offline: last 60 min ago, g_wifi_ok=0, live down -> no trigger,
 *      no attempt, but g_ntp_last IS pushed to now (retry next
 *      interval, not a tight loop); g_wifi_ok stays 0.
 *   4. interval=0: last 60 min ago -> no trigger, last unchanged.
 *   5. manual button defers: last 60 min ago (due), call ntp_btn_cb
 *      -> last stamped to now, label says 正在同步 NTP ...; a poll
 *      right after does NOT trigger a periodic sync.
 *   6. connect transition stamps: wifi 0->1 -> connect log count +1,
 *      g_ntp_last stamped to now, periodic count unchanged.
 *   7. dropdown change: initial selection is 30 min (idx 2, no conf
 *      file at build); pick 关闭 -> min 0, last stamped, conf has
 *      interval_min=0, label says 已关闭; pick back to 30 分钟 ->
 *      min 30, conf has interval_min=30.
 *   8. config round-trip: write interval_min=15, load -> 15; write
 *      interval_min=999, load -> falls back to 30; save -> file has
 *      interval_min=30.
 * Build: gcc -O1 -g -I. -Isrc test/test_ntp_auto.c [all src .c except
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
#include "net.h"

void ntp_btn_cb(lv_event_t *e);    /* ui_clock.c (not in a header) */
void ntp_auto_dd_cb(lv_event_t *e); /* ui_clock.c (not in a header) */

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

static char *read_file(const char *path)
{
    static char buf[256];
    FILE *f = fopen(path, "r");
    if (!f) return NULL;
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    buf[n] = 0;
    fclose(f);
    return buf;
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
static void set_wp_auto(int src_net, int mins, long last)
{
    pthread_mutex_lock(&g_lock);
    g_wp_source_net = src_net;
    g_wp_auto_min = mins;
    g_wp_auto_last = last;
    g_wp_random_apply = 0;
    g_worker_busy = 0;
    pthread_mutex_unlock(&g_lock);
}
static void set_ntp(int mins, long last)
{
    pthread_mutex_lock(&g_lock);
    g_ntp_auto_min = mins;
    g_ntp_last = last;
    pthread_mutex_unlock(&g_lock);
}
static long get_ntp_last(void)
{
    long v;
    pthread_mutex_lock(&g_lock); v = g_ntp_last; pthread_mutex_unlock(&g_lock);
    return v;
}
static int get_ntp_min(void)
{
    int v;
    pthread_mutex_lock(&g_lock); v = g_ntp_auto_min; pthread_mutex_unlock(&g_lock);
    return v;
}
/* count occurrences of needle in the log ring (snapshot under lock) */
static int log_count(const char *needle)
{
    char copy[8192];
    pthread_mutex_lock(&g_lock);
    snprintf(copy, sizeof(copy), "%s", g_log);
    pthread_mutex_unlock(&g_lock);
    int n = 0;
    const char *p = copy;
    size_t nl = strlen(needle);
    while ((p = strstr(p, needle)) != NULL) { n++; p += nl; }
    return n;
}
/* wait up to timeout_ms for the NTP thread to go idle (running==0) */
static int wait_ntp_idle(long timeout_ms)
{
    long t0 = now_ms();
    while (now_ms() - t0 < timeout_ms) {
        int r;
        pthread_mutex_lock(&g_lock); r = g_ntp_running; pthread_mutex_unlock(&g_lock);
        if (r == 0) return 1;
        usleep(100 * 1000);
    }
    return 0;
}
static void poll1(void) { ui_poll_cb(NULL); }
static void poll3(void) { ui_poll_cb(NULL); ui_poll_cb(NULL); ui_poll_cb(NULL); }

int main(void)
{
    /* fake wpa_cli / ip on PATH, driven by a state file */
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
    system("chmod +x /tmp/fakebin/wpa_cli /tmp/fakebin/ip");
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

    /* ---- 0. prime: wifi ok, warmed (warm-up skipped), wallpaper
     * source=本地 / interval=关闭, NTP interval=30, last=now -- the
     * 0->1 transition stamps g_ntp_last and logs the connect sync. */
    write_file("/tmp/fakebin/state", "up");
    set_wifi_ok(1);
    set_warmed(1);
    set_wp_auto(0, 0, time(NULL));
    {
        long before = time(NULL);
        set_ntp(30, before);
        poll3();
        long after = time(NULL);
        long stamped = get_ntp_last();
        CHECK(log_count("ntp: auto sync on connect") >= 1,
              "prime: connect sync logged");
        CHECK(stamped >= before && stamped <= after + 1,
              "prime: g_ntp_last stamped by the 0->1 transition");
    }
    CHECK(wait_ntp_idle(15000), "prime: NTP thread settled (idle again)");

    /* ---- 1. due + online + idle: MUST trigger ---- */
    {
        int pc0 = log_count("ntp: periodic sync");
        int tc0 = log_count("ntp: trying");
        long before = time(NULL);
        set_ntp(30, before - 3600);   /* 60 min ago, interval 30 */
        poll1();
        long after = time(NULL);
        long stamped = get_ntp_last();
        CHECK(log_count("ntp: periodic sync") == pc0 + 1,
              "case1/due-online: periodic log line added");
        CHECK(log_count("ntp: periodic sync (interval 30m)") == pc0 + 1,
              "case1/due-online: periodic log names the 30m interval");
        CHECK(stamped >= before && stamped <= after + 1,
              "case1/due-online: g_ntp_last stamped to now");
        /* the attempt thread logs "ntp: trying" as its first action
         * (once per host -- three lines per attempt, and DNS fails so
         * fast they can all land between two polls, so wait for the
         * count to GROW, not for an exact +1). */
        {
            int tc1 = tc0;
            long t0 = now_ms();
            while (now_ms() - t0 < 5000) {
                tc1 = log_count("ntp: trying");
                if (tc1 > tc0) break;
                usleep(100 * 1000);
            }
            CHECK(tc1 > tc0,
                  "case1/due-online: an NTP attempt really started");
        }
    }
    CHECK(wait_ntp_idle(15000), "case1: NTP thread settled (idle again)");

    /* ---- 2. within interval: must NOT trigger ---- */
    {
        int pc0 = log_count("ntp: periodic sync");
        int tc0 = log_count("ntp: trying");
        long last = time(NULL) - 600;   /* 10 min ago, interval 30 */
        set_ntp(30, last);
        poll1();
        usleep(300 * 1000);   /* give a stray thread time to show itself */
        CHECK(log_count("ntp: periodic sync") == pc0,
              "case2/within-interval: no periodic log line");
        CHECK(get_ntp_last() == last,
              "case2/within-interval: g_ntp_last unchanged");
        CHECK(log_count("ntp: trying") == tc0,
              "case2/within-interval: no NTP attempt started");
    }

    /* ---- 3. offline: must NOT trigger, but timer IS pushed ---- */
    {
        write_file("/tmp/fakebin/state", "down");
        int pc0 = log_count("ntp: periodic sync");
        int tc0 = log_count("ntp: trying");
        long before = time(NULL);
        set_ntp(30, before - 3600);
        set_wifi_ok(0);
        poll1();
        long after = time(NULL);
        long stamped = get_ntp_last();
        CHECK(log_count("ntp: periodic sync") == pc0,
              "case3/offline: no periodic log line");
        CHECK(log_count("ntp: trying") == tc0,
              "case3/offline: no NTP attempt started");
        CHECK(stamped >= before && stamped <= after + 1,
              "case3/offline: g_ntp_last pushed to now (retry next interval)");
        pthread_mutex_lock(&g_lock);
        int still0 = g_wifi_ok;
        pthread_mutex_unlock(&g_lock);
        CHECK(still0 == 0, "case3/offline: g_wifi_ok stays 0 (no false heal)");
        /* restore online; consume the 0->1 transition before case 4 */
        write_file("/tmp/fakebin/state", "up");
        set_wifi_ok(1);
        poll1();
    }
    CHECK(wait_ntp_idle(15000), "case3: NTP thread settled (idle again)");

    /* ---- 4. interval=0: must NOT trigger ---- */
    {
        int pc0 = log_count("ntp: periodic sync");
        long last = time(NULL) - 3600;
        set_ntp(0, last);
        poll1();
        usleep(300 * 1000);
        CHECK(log_count("ntp: periodic sync") == pc0,
              "case4/interval-off: no periodic log line");
        CHECK(get_ntp_last() == last,
              "case4/interval-off: g_ntp_last unchanged");
        set_ntp(30, time(NULL));
    }

    /* ---- 5. manual button defers the next automatic sync ---- */
    {
        int pc0 = log_count("ntp: periodic sync");
        long before = time(NULL);
        set_ntp(30, before - 3600);   /* due */
        ntp_btn_cb(NULL);
        long stamped = get_ntp_last();
        CHECK(stamped >= before && stamped <= time(NULL) + 1,
              "case5/manual: g_ntp_last stamped by the button");
        CHECK(strstr(lv_label_get_text(g_ntp_label), "正在同步 NTP") != NULL,
              "case5/manual: label says 正在同步 NTP ...");
        poll1();
        CHECK(log_count("ntp: periodic sync") == pc0,
              "case5/manual: no periodic trigger right after manual sync");
        CHECK(get_ntp_last() >= before,
              "case5/manual: g_ntp_last still stamped (poll did not move it)");
    }
    CHECK(wait_ntp_idle(15000), "case5: NTP thread settled (idle again)");

    /* ---- 6. connect transition stamps (and is not periodic) ---- */
    {
        set_wifi_ok(0);
        poll1();   /* prev_ok -> 0; last is recent so nothing is due */
        int cc0 = log_count("ntp: auto sync on connect");
        int pc0 = log_count("ntp: periodic sync");
        long before = time(NULL);
        set_wifi_ok(1);
        poll1();
        long after = time(NULL);
        long stamped = get_ntp_last();
        CHECK(log_count("ntp: auto sync on connect") == cc0 + 1,
              "case6/connect: connect log line added");
        CHECK(stamped >= before && stamped <= after + 1,
              "case6/connect: g_ntp_last stamped by the transition");
        CHECK(log_count("ntp: periodic sync") == pc0,
              "case6/connect: no periodic line (transition is not periodic)");
    }
    CHECK(wait_ntp_idle(15000), "case6: NTP thread settled (idle again)");

    /* ---- 7. dropdown change: value + timer + conf + label ---- */
    {
        CHECK(lv_dropdown_get_selected(g_ntp_auto_dd) == 2,
              "case7/dropdown: initial selection is 30 min (idx 2, default)");
        long before = time(NULL);
        lv_dropdown_set_selected(g_ntp_auto_dd, 0);   /* 关闭 */
        lv_event_send(g_ntp_auto_dd, LV_EVENT_VALUE_CHANGED, NULL);
        CHECK(get_ntp_min() == 0, "case7/dropdown: pick 关闭 -> min 0");
        CHECK(get_ntp_last() >= before,
              "case7/dropdown: g_ntp_last stamped on change");
        char *c = read_file(NTP_CONF);
        CHECK(c && strstr(c, "interval_min=0") != NULL,
              "case7/dropdown: conf saved with interval_min=0");
        CHECK(strstr(lv_label_get_text(g_ntp_label), "已关闭") != NULL,
              "case7/dropdown: label says NTP 自动更新：已关闭");
        lv_dropdown_set_selected(g_ntp_auto_dd, 2);   /* 30 分钟 */
        lv_event_send(g_ntp_auto_dd, LV_EVENT_VALUE_CHANGED, NULL);
        CHECK(get_ntp_min() == 30, "case7/dropdown: pick 30 分钟 -> min 30");
        c = read_file(NTP_CONF);
        CHECK(c && strstr(c, "interval_min=30") != NULL,
              "case7/dropdown: conf saved with interval_min=30");
    }

    /* ---- 8. config load/save round-trip ---- */
    {
        write_file(NTP_CONF, "interval_min=15\n");
        ntp_config_load();
        CHECK(get_ntp_min() == 15, "case8/config: load interval_min=15 -> 15");
        write_file(NTP_CONF, "interval_min=999\n");
        ntp_config_load();
        CHECK(get_ntp_min() == 30, "case8/config: load interval_min=999 -> falls back to 30");
        ntp_config_save();
        char *c = read_file(NTP_CONF);
        CHECK(c && strstr(c, "interval_min=30") != NULL,
              "case8/config: save writes interval_min=30");
    }

    printf(failures ? "NTP_AUTO TEST: %d FAILURES\n" : "NTP_AUTO TEST: all checks passed\n", failures);
    /* do not leave the fake wpa_cli/ip + state="up" behind for later
     * suite tests: /tmp/fakebin is shared, and a later test that
     * probes the live state would read our "up" as its own network. */
    unlink("/tmp/fakebin/wpa_cli");
    unlink("/tmp/fakebin/ip");
    unlink("/tmp/fakebin/state");
    return failures ? 1 : 0;
}
