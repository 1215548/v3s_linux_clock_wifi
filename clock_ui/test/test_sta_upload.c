/* Host test for v2.13 -- STA-mode web upload + wallpaper-screen IP hint.
 *
 * (a) STA upload service: on every g_wifi_ok 0->1 transition ui_poll_cb
 *     calls mode_sm_ensure_wallpaper_server(), which starts
 *     wallpaper_server (the exact AP-switch command) only if it is not
 *     already running, and logs "sta: wallpaper_server started,
 *     alive=<0|1>". Checks:
 *   1. offline (0 stays 0): no start command, no sta log line.
 *   2. 0->1 with the server down: exactly one start command, log has
 *      "sta: wallpaper_server started, alive=1".
 *   3. ticks while still online (no new transition) and a direct
 *      ensure call while it runs: no second start command.
 *   4. start failure (server never comes alive): ensure returns 0,
 *      log has "alive=0", exactly one start attempt.
 *   5. AP-exit path: after the server is killed (as ap_daemons_stop
 *      does), the next 0->1 transition starts it again.
 * (b) IP hint line (g_wp_ip_label on scr_wp, refreshed by
 *     wp_ip_label_refresh + the ui_poll tick + wp_show_mode):
 *   6. no wlan0 address -> "未联网，无 IP".
 *   7. wlan0 = 172.20.10.5 (fake getifaddrs) -> line 1 has the IP,
 *      line 2 has "http://172.20.10.5:8080".
 *   8. the ui_poll tick path refreshes it: load scr_wp, flip the fake
 *      address, one ui_poll_cb, text follows.
 *   9. geometry: status bottom <= IP top <= IP bottom <= list top,
 *      list bottom <= 428 (bottom hint), also with a two-line status.
 * The fake shell is injected via mode_sm_set_shell (as in
 * test_mode_sm.c); the fake getifaddrs interposes libc's (only
 * wp_ap_url calls it). The real NTP thread is exercised on the
 * transition (its DNS fails fast in the sandbox, like test_ntp_on_
 * connect.c); the warm-up is skipped via g_wp_warmed=1.
 * Build: gcc -O1 -g -I. -Isrc test/test_sta_upload.c
 *        $(ls src/*.c | grep -v main.c) $(find lvgl/src -name '*.c')
 *        lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c
 *        -lpthread -lm
 * Run:   unshare -rm sh -c 'mkdir -p /data && mount -t tmpfs tmpfs
 *        /data && /tmp/test_sta_upload'
 * Exit 0 = all checks pass. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include "common.h"
#include "mode_sm.h"
#include "wallpaper.h"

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
static void pump(int n)
{
    for (int i = 0; i < n; i++) { lv_tick_inc(5); lv_timer_handler(); usleep(1000); }
}

/* ---- fake shell (mode_sm injection) ---- */
static int fake_proc_www = 0;
static int fake_fail_www = 0;
static char cmdlog[8192];
static int cmdlog_len = 0;
static void cmd_count(const char *sub, int *out)
{
    int n = 0; const char *p = cmdlog;
    while ((p = strstr(p, sub)) != NULL) { n++; p += strlen(sub); }
    *out = n;
}
static int fake_shell(const char *cmd)
{
    int l = (int)strlen(cmd);
    if (cmdlog_len + l + 2 < (int)sizeof(cmdlog)) {
        memcpy(cmdlog + cmdlog_len, cmd, l); cmdlog_len += l;
        cmdlog[cmdlog_len++] = '\n'; cmdlog[cmdlog_len] = 0;
    }
    if (strstr(cmd, "killall") && strstr(cmd, "wallpaper_server")) { fake_proc_www = 0; return 0; }
    if (strstr(cmd, "pidof wallpaper_server")) return fake_proc_www ? 0 : 1;
    if (strstr(cmd, "wallpaper_server --root /www --port 8080")) {
        if (!fake_fail_www) fake_proc_www = 1;
        return 0;
    }
    return 0;
}

/* ---- fake getifaddrs (only wp_ap_url calls it) ---- */
static int fake_has_ip = 0;
static struct sockaddr_in fake_sin_wlan0, fake_sin_lo;
static struct ifaddrs fake_ifa_wlan0, fake_ifa_lo;
int getifaddrs(struct ifaddrs **ifap)
{
    *ifap = fake_has_ip ? &fake_ifa_wlan0 : &fake_ifa_lo;
    return 0;
}
void freeifaddrs(struct ifaddrs *ifa) { (void)ifa; }

static void set_wifi_ok(int v)
{
    pthread_mutex_lock(&g_lock); g_wifi_ok = v; pthread_mutex_unlock(&g_lock);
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

int main(void)
{
    /* fake wlan0 address 172.20.10.5 (STA DHCP lease) */
    memset(&fake_sin_wlan0, 0, sizeof fake_sin_wlan0);
    fake_sin_wlan0.sin_family = AF_INET;
    inet_pton(AF_INET, "172.20.10.5", &fake_sin_wlan0.sin_addr);
    fake_ifa_wlan0.ifa_next = &fake_ifa_lo;
    fake_ifa_wlan0.ifa_name = "wlan0";
    fake_ifa_wlan0.ifa_addr = (struct sockaddr *)&fake_sin_wlan0;
    memset(&fake_sin_lo, 0, sizeof fake_sin_lo);
    fake_sin_lo.sin_family = AF_INET;
    inet_pton(AF_INET, "127.0.0.1", &fake_sin_lo.sin_addr);
    fake_ifa_lo.ifa_next = NULL;
    fake_ifa_lo.ifa_name = "lo";
    fake_ifa_lo.ifa_addr = (struct sockaddr *)&fake_sin_lo;

    mode_sm_set_shell(fake_shell);
    setenv("FAKE_TIME_EPOCH", "1796126400", 1);   /* sane clock */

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
    set_warmed(1);      /* skip the warm-up downloads: not under test */

    /* ---- 1. offline: no start, no sta log line ---- */
    set_wifi_ok(0);
    ui_poll_cb(NULL); ui_poll_cb(NULL);
    {
        int n = -1; cmd_count("wallpaper_server --root /www --port 8080", &n);
        CHECK(n == 0, "sta/offline: no server start while g_wifi_ok=0");
        CHECK(!log_contains("sta: wallpaper_server"),
              "sta/offline: no sta log line while offline");
    }

    /* ---- 2. 0->1 with the server down: exactly one start ---- */
    cmdlog_len = 0; cmdlog[0] = 0;
    set_wifi_ok(1);
    ui_poll_cb(NULL);
    {
        int n = -1; cmd_count("wallpaper_server --root /www --port 8080", &n);
        CHECK(n == 1, "sta/0->1: exactly one server start on the transition");
        CHECK(log_contains("sta: wallpaper_server started, alive=1"),
              "sta/0->1: log has \"sta: wallpaper_server started, alive=1\"");
        CHECK(fake_proc_www == 1, "sta/0->1: fake server is up after the start");
    }

    /* ---- 3. still online: no repeat; direct ensure while running ---- */
    cmdlog_len = 0; cmdlog[0] = 0;
    ui_poll_cb(NULL); ui_poll_cb(NULL);
    {
        int n = -1; cmd_count("wallpaper_server --root /www --port 8080", &n);
        CHECK(n == 0, "sta/online: no repeat start on later ticks (no new transition)");
    }
    {
        int n_before = -1, n_after = -1;
        cmd_count("wallpaper_server --root /www --port 8080", &n_before);
        CHECK(mode_sm_ensure_wallpaper_server() == 1,
              "sta/ensure-running: returns 1 when the server is up");
        cmd_count("wallpaper_server --root /www --port 8080", &n_after);
        CHECK(n_after == n_before, "sta/ensure-running: no start command when already running");
    }

    /* ---- 4. start failure: returns 0, alive=0 logged, one attempt ---- */
    fake_proc_www = 0; fake_fail_www = 1;
    cmdlog_len = 0; cmdlog[0] = 0;
    CHECK(mode_sm_ensure_wallpaper_server() == 0,
          "sta/ensure-fail: returns 0 when the server never comes alive");
    {
        int n = -1; cmd_count("wallpaper_server --root /www --port 8080", &n);
        CHECK(n == 1, "sta/ensure-fail: exactly one start attempt");
        CHECK(log_contains("sta: wallpaper_server started, alive=0"),
              "sta/ensure-fail: log has \"sta: wallpaper_server started, alive=0\"");
    }
    fake_fail_www = 0;

    /* ---- 5. AP-exit path: killed server restarts on the next 0->1 ---- */
    fake_proc_www = 0;   /* as ap_daemons_stop's killall would leave it */
    cmdlog_len = 0; cmdlog[0] = 0;
    set_wifi_ok(0); ui_poll_cb(NULL);
    set_wifi_ok(1); ui_poll_cb(NULL);
    {
        int n = -1; cmd_count("wallpaper_server --root /www --port 8080", &n);
        CHECK(n == 1, "sta/reconnect: next 0->1 restarts the server after the AP-exit kill");
        CHECK(log_contains("sta: wallpaper_server started, alive=1"),
              "sta/reconnect: log has the alive=1 line again");
    }

    /* ---- 6. IP label: no address ---- */
    fake_has_ip = 0;
    wp_ip_label_refresh();
    CHECK(g_wp_ip_label != NULL, "ip/label: g_wp_ip_label exists (build_wp)");
    CHECK(strcmp(lv_label_get_text(g_wp_ip_label), "未联网，无 IP") == 0,
          "ip/no-ip: label shows \"未联网，无 IP\"");

    /* ---- 7. IP label: STA address ---- */
    fake_has_ip = 1;
    wp_ip_label_refresh();
    {
        const char *t = lv_label_get_text(g_wp_ip_label);
        CHECK(strstr(t, "本机 IP：172.20.10.5") != NULL,
              "ip/sta: line 1 shows the STA IP");
        CHECK(strstr(t, "http://172.20.10.5:8080") != NULL,
              "ip/sta: line 2 shows the upload URL with :8080");
    }

    /* ---- 8. tick path: ui_poll refreshes the label on scr_wp ---- */
    lv_scr_load(scr_wp);
    pump(5);
    fake_has_ip = 0;
    ui_poll_cb(NULL);
    CHECK(strcmp(lv_label_get_text(g_wp_ip_label), "未联网，无 IP") == 0,
          "ip/tick: poll tick clears the label when the address is gone");
    fake_has_ip = 1;
    ui_poll_cb(NULL);
    CHECK(strstr(lv_label_get_text(g_wp_ip_label), "http://172.20.10.5:8080") != NULL,
          "ip/tick: poll tick shows the URL when the address appears");

    /* ---- 9. geometry: no overlap, list keeps its new slot ---- */
    pump(5);
    int st_h0 = lv_obj_get_height(g_wp_status);
    {
        int st_y = lv_obj_get_y(g_wp_status), st_h = lv_obj_get_height(g_wp_status);
        int ip_y = lv_obj_get_y(g_wp_ip_label), ip_h = lv_obj_get_height(g_wp_ip_label);
        int li_y = lv_obj_get_y(g_wp_list), li_h = lv_obj_get_height(g_wp_list);
        CHECK(ip_y >= st_y + st_h, "geom: IP label top is at or below the status bottom");
        CHECK(li_y >= ip_y + ip_h, "geom: list top is at or below the IP label bottom");
        CHECK(li_y + li_h <= 428, "geom: list bottom is above the bottom hint (y=428)");
        CHECK(li_y == 268 && li_h == 146, "geom: list is at (20,268) 360x146");
        CHECK(ip_y == 224, "geom: IP label is at y=224");
    }
    /* two-line status: the label must still not overlap the IP line.
     * (69 ASCII chars in the path push the ~776px text over the 760px
     * width, so it really wraps.) */
    lv_label_set_text(g_wp_status, "已选预览：/data/wallpaper/0123456789abcdef0123456789abcdef0123456789abcdef01.jpg（点“设为壁纸”应用）");
    pump(5);
    {
        int st_y = lv_obj_get_y(g_wp_status), st_h = lv_obj_get_height(g_wp_status);
        int ip_y = lv_obj_get_y(g_wp_ip_label);
        CHECK(st_h > st_h0, "geom/2line-status: status really wrapped to two lines");
        CHECK(ip_y >= st_y + st_h, "geom/2line-status: IP label still below a wrapped status");
    }

    printf(failures ? "STA_UPLOAD TEST: %d FAILURES\n" : "STA_UPLOAD TEST: all checks passed\n", failures);
    return failures ? 1 : 0;
}
