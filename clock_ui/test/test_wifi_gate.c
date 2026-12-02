/* Host test for v2.0.3 symptom C -- the 随机壁纸 (random wallpaper)
 * button gate must check LIVE state, not the cached g_wifi_ok flag.
 * Board report 2026-12-01 00:18 (v2.0.2): after switching from web
 * upload back to station and connecting, tapping 随机壁纸 said
 * "无网络：请先联网再点随机壁纸" -- but the download ran anyway and then
 * reported "随机预览已就绪". The gate read only the stale cached flag
 * (the mode-switch-back success path never set it to 1), while the
 * download thread just ran curl. Now the gate probes live state
 * (wpa_state=COMPLETED + has IP, via the same wifi_probe() as
 * wait_wifi_connected) and heals the flag on success; if the gate says
 * no network the download does NOT start.
 *
 * Method: fake wpa_cli / ip / curl scripts on PATH (a temp dir whose
 * scripts read a state file: "up" = COMPLETED + IP, "down" =
 * DISCONNECTED + no IP). The real wifi.c + ui_wp.c run against them.
 * Two cases, both with a STALE g_wifi_ok=0 (as after a failed-verdict
 * switch-back):
 *   1. live-connected: tap must PASS the gate (status "正在从
 *      picsum.photos 下载…", worker busy=1, g_wifi_ok healed to 1).
 *   2. live-disconnected: tap must REFUSE (status "无网络…", busy=0,
 *      no download started -- the fake curl writes a marker file if it
 *      ever runs, and it must not exist).
 * The fake curl sleeps 2s so the download thread is still busy when the
 * pass case is asserted (the thread is detached; the process exits
 * before it finishes -- the gate decision is what is asserted, not the
 * download result).
 * Build: gcc -O1 -g -I. -Isrc test/test_wifi_gate.c [all src .c except
 *        main.c] [all lvgl .c] lv_drivers/indev/evdev.c
 *        lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm
 * Exit 0 = all checks pass. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "common.h"
#include "wifi.h"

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
static void tap(int x, int y)
{
    stage_pt.x = x; stage_pt.y = y;
    stage_state = LV_INDEV_STATE_PR; pump(10);
    stage_state = LV_INDEV_STATE_REL; pump(10);
}

static void write_file(const char *path, const char *content)
{
    FILE *f = fopen(path, "w");
    if (f) { fputs(content, f); fclose(f); }
}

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

    build_wp();
    lv_scr_load(scr_wp);
    pump(10);

    /* ---- 1. stale flag + LIVE connected: gate passes, flag heals ---- */
    write_file("/tmp/fakebin/state", "up");
    unlink("/tmp/fakebin/curl_ran");
    pthread_mutex_lock(&g_lock);
    g_wifi_ok = 0; g_worker_busy = 0;
    snprintf(g_wifi_ssid, sizeof(g_wifi_ssid), "%s", "");
    pthread_mutex_unlock(&g_lock);
    tap(95, 144);   /* 随机壁纸 button (20,120,150,48) */
    CHECK(strstr(lv_label_get_text(g_wp_status), "正在从 picsum.photos 下载") != NULL,
          "gate/live-up: status says downloading (no false 无网络)");
    CHECK(g_worker_busy == 1, "gate/live-up: download thread started (busy=1)");
    pthread_mutex_lock(&g_lock);
    int healed = g_wifi_ok;
    char ssid[64]; snprintf(ssid, sizeof(ssid), "%s", g_wifi_ssid);
    pthread_mutex_unlock(&g_lock);
    CHECK(healed == 1, "gate/live-up: g_wifi_ok healed to 1 by the live probe");
    CHECK(strcmp(ssid, "iPhone 13") == 0, "gate/live-up: g_wifi_ssid healed to iPhone 13");
    /* The download runs on a detached thread: give it a bounded window
     * to spawn + exec the fake curl before asserting -- it touches the
     * marker first thing on exec. Without this the check is a race
     * (failed 2 of 3 standalone runs on a loaded host, 2026-12-02):
     * the main thread can reach the access() before the thread has
     * even started. If the gate refused, the marker never appears,
     * so the wait does not weaken the assertion. */
    int waited = 0;
    while (access("/tmp/fakebin/curl_ran", F_OK) != 0 && waited < 2000) { usleep(10000); waited += 10; }
    CHECK(access("/tmp/fakebin/curl_ran", F_OK) == 0, "gate/live-up: curl actually ran (download started)");
    sleep(3);   /* let the detached download thread finish + clear busy */

    /* ---- 2. stale flag + LIVE disconnected: gate refuses, no download ---- */
    write_file("/tmp/fakebin/state", "down");
    unlink("/tmp/fakebin/curl_ran");
    pthread_mutex_lock(&g_lock);
    g_wifi_ok = 0; g_worker_busy = 0;
    pthread_mutex_unlock(&g_lock);
    tap(95, 144);
    CHECK(strcmp(lv_label_get_text(g_wp_status), "无网络：请先联网再点随机壁纸") == 0,
          "gate/live-down: status says 无网络");
    CHECK(g_worker_busy == 0, "gate/live-down: no download started (busy=0)");
    CHECK(access("/tmp/fakebin/curl_ran", F_OK) != 0,
          "gate/live-down: curl never ran (gate and download agree)");
    pthread_mutex_lock(&g_lock);
    int still0 = g_wifi_ok;
    pthread_mutex_unlock(&g_lock);
    CHECK(still0 == 0, "gate/live-down: g_wifi_ok stays 0 (no false heal)");

    printf(failures ? "WIFI_GATE TEST: %d FAILURES\n" : "WIFI_GATE TEST: all checks passed\n", failures);
    return failures ? 1 : 0;
}
