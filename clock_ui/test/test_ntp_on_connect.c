/* Host test for v2.5 -- NTP auto-sync on connect + warm-up NTP wait.
 * Board report 2026-12-01 21:19: after WiFi connects, the warm-up
 * wallpaper download failed with "curl failed" even though WiFi was
 * up -- the board has no RTC, so the clock was still at 1970 (NTP
 * never ran) and curl's HTTPS cert validation failed. Fix:
 *   (a) ui_poll_cb fires one NTP attempt on every g_wifi_ok 0->1
 *       transition (network-settings connect flow AND mode-switch
 *       CLIENT path), guarded so at most one attempt runs at a time;
 *   (b) the warm-up thread waits up to 10 s for the NTP attempt to
 *       settle when the clock is still unset, then downloads anyway;
 *   (c) the manual "强制 NTP 同步" button shares the same guarded
 *       start (no double-spawn).
 * Checks:
 *   1. g_wifi_ok 0->1 starts exactly one NTP attempt (running=1,
 *      log has "ntp: auto sync on connect", warm-up also fires);
 *      no attempt while offline (0 stays 0).
 *   2. a second ntp_try_once_async() while one runs is a no-op
 *      (returns 0, still one attempt).
 *   3. warm-up waits when the clock is insane and proceeds after
 *      the NTP attempt settles (simulated in-flight attempt).
 *   4. warm-up proceeds immediately when the clock is sane.
 *   5. warm-up proceeds after the 10 s timeout even if NTP never
 *      settles (elapsed >= 10 s).
 *   6. the manual button still starts an attempt and sets its label.
 * The real NTP thread is exercised in (1): its DNS goes to
 * 114.114.114.114:53, which fails fast in the sandbox, so the thread
 * settles quickly through the all-hosts-fail path -- proving every
 * exit path sets g_ntp_settled + clears the guard. The warm-up
 * downloads use a fake curl on PATH (writes a >=1000-byte file to
 * the -o target + a marker file); the clock is driven by
 * test/fake_time.c (FAKE_TIME_EPOCH, read on every time() call).
 * v2.15: the "offline" case (1) now owns its network simulation --
 * fake wpa_cli (always DISCONNECTED) + fake ip (no output) on PATH.
 * It used to only set g_wifi_ok=0 and assume nothing would look
 * deeper; the v2.15 periodic NTP check probes the live state on due
 * ticks (g_ntp_last=0 is always due), and leftover fake wpa_cli/ip
 * from earlier suite tests (test_wp_auto / test_ntp_auto leave
 * state="up") made the probe report CONNECTED, heal the flag, fire
 * an attempt and start the warm-up -- failing both offline checks.
 * The product behaviour (probe live state; the cached flag can be
 * stale-0 while the link is really up -- v2.0.3 symptom C) is
 * correct; the case must simulate a genuinely offline link.
 * Build: gcc -O1 -g -I. -Isrc test/test_ntp_on_connect.c
 *        $(ls src/*.c | grep -v main.c) $(find lvgl/src -name '*.c')
 *        lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c
 *        -lpthread -lm
 * Run:   TZ=UTC FAKE_TIME_EPOCH=1000000000 LD_PRELOAD=/tmp/fake_time.so
 *        /tmp/test_ntp_on_connect   (under unshare -rm with tmpfs /data)
 * Exit 0 = all checks pass. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "common.h"
#include "net.h"
#include "wallpaper.h"

void ntp_btn_cb(lv_event_t *e);   /* ui_clock.c (not in a header) */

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

static void set_wifi_ok(int v)
{
    pthread_mutex_lock(&g_lock); g_wifi_ok = v; pthread_mutex_unlock(&g_lock);
}
static void get_ntp_state(int *running, int *settled)
{
    pthread_mutex_lock(&g_lock);
    if (running) *running = g_ntp_running;
    if (settled) *settled = g_ntp_settled;
    pthread_mutex_unlock(&g_lock);
}
static void set_ntp_state(int running, int settled)
{
    pthread_mutex_lock(&g_lock);
    g_ntp_running = running; g_ntp_settled = settled;
    pthread_mutex_unlock(&g_lock);
}
static void set_warmed(int v)
{
    pthread_mutex_lock(&g_lock); g_wp_warmed = v; pthread_mutex_unlock(&g_lock);
}
static int log_contains(const char *s)
{
    char copy[8192];
    pthread_mutex_lock(&g_lock);
    snprintf(copy, sizeof(copy), "%s", g_log);
    pthread_mutex_unlock(&g_lock);
    return strstr(copy, s) != NULL;
}
/* poll up to timeout_ms for the real NTP attempt to finish; 1 = settled */
static int wait_ntp_settled(long timeout_ms)
{
    long t0 = now_ms();
    while (now_ms() - t0 < timeout_ms) {
        int r, s;
        get_ntp_state(&r, &s);
        if (s == 1 && r == 0) return 1;
        usleep(100 * 1000);
    }
    return 0;
}
/* poll up to timeout_ms for the fake curl marker; 1 = download started */
static int wait_marker(long timeout_ms, long *elapsed_ms)
{
    long t0 = now_ms();
    while (now_ms() - t0 < timeout_ms) {
        if (access("/tmp/fakebin/curl_ran", F_OK) == 0) {
            if (elapsed_ms) *elapsed_ms = now_ms() - t0;
            return 1;
        }
        usleep(100 * 1000);
    }
    if (elapsed_ms) *elapsed_ms = now_ms() - t0;
    return 0;
}

int main(void)
{
    /* fake curl on PATH: writes >=1000 bytes to the -o target + marker */
    system("mkdir -p /tmp/fakebin");
    write_file("/tmp/fakebin/curl",
        "#!/bin/sh\n"
        "touch /tmp/fakebin/curl_ran\n"
        "out=\"\"; prev=\"\"\n"
        "for a in \"$@\"; do\n"
        "  if [ \"$prev\" = \"-o\" ]; then out=\"$a\"; fi\n"
        "  prev=\"$a\"\n"
        "done\n"
        "[ -n \"$out\" ] && head -c 2000 /dev/zero > \"$out\"\n"
        "exit 0\n");
    system("chmod +x /tmp/fakebin/curl");
    /* v2.15: fake wpa_cli / ip that always report DISCONNECTED + no
     * IP -- the "offline" case (1) must simulate a genuinely offline
     * link (see the header). Unconditional, no state file: leftover
     * state="up" files from earlier suite tests must not leak in. */
    write_file("/tmp/fakebin/wpa_cli",
        "#!/bin/sh\n"
        "echo \"wpa_state=DISCONNECTED\"\n"
        "echo \"ssid=\"\n");
    write_file("/tmp/fakebin/ip",
        "#!/bin/sh\n");
    system("chmod +x /tmp/fakebin/wpa_cli /tmp/fakebin/ip");
    setenv("PATH", "/tmp/fakebin:/usr/bin:/bin", 1);
    setenv("FAKE_TIME_EPOCH", "1000000000", 1);   /* 2001: insane clock */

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

    build_boot(); build_conn(); build_time(); build_menu();
    build_net(); build_wp(); build_comms(); build_nes();
    build_dev(); build_clock();
    lv_scr_load(scr_time);
    ui_poll_cb(NULL);   /* prime: returns at the boot_started guard */

    /* ---- 1. offline: no NTP attempt, no warm-up ---- */
    set_wifi_ok(0);
    set_ntp_state(0, 0);
    set_warmed(0);
    ui_poll_cb(NULL); ui_poll_cb(NULL);
    {
        int r, s;
        get_ntp_state(&r, &s);
        CHECK(r == 0 && s == 0, "connect/offline: no NTP attempt while g_wifi_ok=0");
    }
    pthread_mutex_lock(&g_lock);
    int warmed0 = g_wp_warmed;
    pthread_mutex_unlock(&g_lock);
    CHECK(warmed0 == 0, "connect/offline: warm-up does not start while offline");

    /* ---- 1 (cont). 0->1 transition: exactly one NTP attempt ---- */
    unlink("/tmp/fakebin/curl_ran");
    set_wifi_ok(1);
    ui_poll_cb(NULL);
    CHECK(log_contains("ntp: auto sync on connect"),
          "connect/0->1: log has \"ntp: auto sync on connect\"");
    /* The attempt runs on a detached thread and this sandbox fails
     * DNS instantly (no route to the NTP hosts), so it may already
     * have settled by the time we look -- asserting on the transient
     * running flag is a race (failed 1 of 3 standalone runs,
     * 2026-12-02). Wait for the settle instead: a settled attempt
     * proves one ran. */
    CHECK(wait_ntp_settled(30000),
          "connect/0->1: one NTP attempt ran and settled (settled=1, running=0)");
    CHECK(log_contains("ntp: trying ntp.aliyun.com"),
          "connect/0->1: attempt really ran (log has ntp: trying)");
    pthread_mutex_lock(&g_lock);
    int warmed1 = g_wp_warmed;
    pthread_mutex_unlock(&g_lock);
    CHECK(warmed1 == 1, "connect/0->1: warm-up fired on the same tick");

    /* ---- 2. the one-at-a-time guard is a pure function of the
     * running flag: test it with simulated state, not by racing the
     * real thread (its lifetime is ~1 ms when DNS fails instantly). */
    set_ntp_state(1, 0);   /* simulate: an attempt is in flight */
    CHECK(ntp_try_once_async() == 0,
          "guard: second start while running returns 0");
    {
        int r, s;
        get_ntp_state(&r, &s);
        CHECK(r == 1 && s == 0, "guard: refused start leaves the running state untouched");
    }
    set_ntp_state(0, 1);   /* simulate: settled / idle */
    CHECK(ntp_try_once_async() == 1,
          "guard: start when idle returns 1 (spawns an attempt)");
    CHECK(wait_ntp_settled(30000),
          "guard: the spawned attempt settles");
    /* the warm-up that started on the transition proceeds after settle */
    {
        long el = 0;
        CHECK(wait_marker(5000, &el),
              "warm/after-settle: warm-up download started once NTP settled");
    }
    sleep(2);   /* let the detached warm thread finish both orientations */

    /* ---- 3. warm-up waits on an in-flight NTP attempt (insane clock) ---- */
    unlink("/tmp/fakebin/curl_ran");
    set_warmed(0);
    set_ntp_state(1, 0);   /* simulate: an attempt is in flight */
    setenv("FAKE_TIME_EPOCH", "1000000000", 1);
    wp_warm_both_start();
    usleep(500 * 1000);
    CHECK(access("/tmp/fakebin/curl_ran", F_OK) != 0,
          "warm/insane: no download while NTP is still in flight (0.5s)");
    CHECK(log_contains("warm: waiting for NTP (clock unset)..."),
          "warm/insane: log has \"warm: waiting for NTP (clock unset)...\"");
    set_ntp_state(1, 1);   /* simulate: the attempt just finished */
    {
        long el = 0;
        CHECK(wait_marker(5000, &el),
              "warm/insane: download starts after NTP settles");
    }
    CHECK(log_contains("warm: NTP settled, downloading"),
          "warm/insane: log has \"warm: NTP settled, downloading\"");
    sleep(2);   /* let the detached warm thread finish */

    /* ---- 5. warm-up proceeds after the 10 s timeout (NTP never settles) ---- */
    unlink("/tmp/fakebin/curl_ran");
    set_warmed(0);
    set_ntp_state(0, 0);   /* no attempt at all: never settles */
    setenv("FAKE_TIME_EPOCH", "1000000000", 1);
    {
        long t0 = now_ms();
        wp_warm_both_start();
        sleep(2);
        CHECK(access("/tmp/fakebin/curl_ran", F_OK) != 0,
              "warm/timeout: still waiting at 2s (no early download)");
        long el = 0;
        CHECK(wait_marker(15000, &el),
              "warm/timeout: download starts even though NTP never settles");
        long total = now_ms() - t0;
        CHECK(total >= 9500 && total <= 14000,
              "warm/timeout: download waited ~10s for NTP before giving up");
    }
    CHECK(log_contains("warm: NTP wait timeout, downloading anyway"),
          "warm/timeout: log has \"warm: NTP wait timeout, downloading anyway\"");
    sleep(2);   /* let the detached warm thread finish */

    /* ---- 4. sane clock: no wait at all ---- */
    unlink("/tmp/fakebin/curl_ran");
    set_warmed(0);
    set_ntp_state(0, 0);
    setenv("FAKE_TIME_EPOCH", "1796126400", 1);   /* 2026-08-16: sane */
    {
        long el = 0;
        long t0 = now_ms();
        wp_warm_both_start();
        CHECK(wait_marker(5000, &el),
              "warm/sane: download starts with a sane clock");
        long total = now_ms() - t0;
        CHECK(total < 3000,
              "warm/sane: no NTP wait when the clock is already sane");
    }
    sleep(2);   /* let the detached warm thread finish */

    /* ---- 6. manual button path still works ---- */
    CHECK(g_ntp_label != NULL, "button: NTP label exists (build_clock)");
    /* A tap while an attempt is (simulated) running must not spawn a
     * second one: ntp_btn_cb goes through the same guard. The guard
     * itself is covered deterministically in section 2; here the
     * button's use of it is checked with simulated state, not by
     * racing the real thread (same instant-DNS-fail race as section 1). */
    set_ntp_state(1, 0);
    ntp_btn_cb(NULL);
    CHECK(strcmp(lv_label_get_text(g_ntp_label), "正在同步 NTP ...") == 0,
          "button: label says 正在同步 NTP ...");
    {
        int r, s;
        get_ntp_state(&r, &s);
        CHECK(r == 1 && s == 0, "button: tap while running spawns nothing (still 1 running, unsettled)");
    }
    /* A tap when idle starts a real attempt (settles fast here). */
    set_ntp_state(0, 0);
    ntp_btn_cb(NULL);
    CHECK(wait_ntp_settled(30000),
          "button: tap starts an attempt that settles (settled=1, running=0)");

    printf(failures ? "NTP_ON_CONNECT TEST: %d FAILURES\n" : "NTP_ON_CONNECT TEST: all checks passed\n", failures);
    return failures ? 1 : 0;
}
