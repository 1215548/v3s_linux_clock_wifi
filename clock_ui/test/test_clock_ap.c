/* Host test for v2.1 (item 8) time settings + (item 7) web-upload
 * manual URL -- real LVGL 8.3 + fake pointer indev. Checks, with no
 * fbdev/evdev/board:
 *  - clock_build_date_cmd() builds the exact `date -s` command (24h,
 *    zero-padded) for fixed dates/times, including 08:05 and 00:00
 *  - a REAL tap on a calendar day cell selects that date through the
 *    production event path (lv_calendar VALUE_CHANGED -> cal_value_cb),
 *    and the selected date + the hour/minute rollers feed the command
 *    exactly the way set_time_btn_cb builds it (the button callback
 *    itself is never invoked: it runs `date -s` via system(), which
 *    would change the host clock)
 *  - the calendar's shown month is the current month
 *  - wp_ap_url() + the wallpaper status line: when a wlan0 with an IPv4
 *    address exists (run under `unshare -rn` with a veth named wlan0),
 *    the status line on scr_wp contains
 *    "手动连接：http://<ip>:8080" with the LIVE address; when there is
 *    no wlan0 (plain host run), wp_ap_url() returns 0 and the status
 *    line has no manual URL. Both runs must exit 0.
 * Build: gcc -O1 -g -I. -Isrc test/test_clock_ap.c $(ls src/*.c | grep -v main.c)
 *        $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c
 *        lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm
 * Exit 0 = all checks pass. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "common.h"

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

/* fake pointer indev: the test stages one point + pressed/released */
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
static void press(int x, int y) { stage_pt.x = x; stage_pt.y = y; stage_state = LV_INDEV_STATE_PR; pump(8); }
static void release(void) { stage_state = LV_INDEV_STATE_REL; pump(8); }
static void tap(int x, int y) { press(x, y); release(); pump(10); }

/* the day-grid btnmatrix inside the calendar (row 0 = weekday names,
 * rows 1..6 = days). Returns NULL if the calendar has no btnmatrix. */
static lv_obj_t *cal_btnmatrix(void)
{
    if (!g_clock_cal) return NULL;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(g_clock_cal); i++) {
        lv_obj_t *c = lv_obj_get_child(g_clock_cal, i);
        if (lv_obj_check_type(c, &lv_btnmatrix_class)) return c;
    }
    return NULL;
}

int main(void)
{
    lv_init();
    static lv_disp_draw_buf_t db;
    lv_disp_draw_buf_init(&db, buf1, NULL, 800 * 100);
    static lv_disp_drv_t dd;
    lv_disp_drv_init(&dd);
    dd.hor_res = 800; dd.ver_res = 480; dd.flush_cb = dummy_flush; dd.draw_buf = &db;
    lv_disp_drv_register(&dd);
    static lv_indev_drv_t id;
    lv_indev_drv_init(&id);
    id.type = LV_INDEV_TYPE_POINTER; id.read_cb = fake_read;
    lv_indev_drv_register(&id);

    /* ---- part 1: clock_build_date_cmd() is a pure function ---- */
    char cmd[160];
    clock_build_date_cmd(cmd, sizeof(cmd), 2026, 12, 25, 23, 59);
    CHECK(strcmp(cmd, "date -s \"2026-12-25 23:59:00\" 2>&1") == 0,
          "date -s command for 2026-12-25 23:59 (24h)");
    clock_build_date_cmd(cmd, sizeof(cmd), 2026, 1, 5, 8, 5);
    CHECK(strcmp(cmd, "date -s \"2026-01-05 08:05:00\" 2>&1") == 0,
          "date -s command zero-pads month/day/hour/minute (08:05, not 8:5)");
    clock_build_date_cmd(cmd, sizeof(cmd), 2026, 2, 28, 0, 0);
    CHECK(strcmp(cmd, "date -s \"2026-02-28 00:00:00\" 2>&1") == 0,
          "date -s command for midnight 00:00 (24h, no 12h wrap)");

    /* ---- part 2: calendar tap -> selected date -> rollers -> command ---- */
    ui_config_load();
    build_boot(); build_conn(); build_time(); build_menu(); build_net();
    build_wp(); build_comms(); build_dev(); build_clock();
    toast_init();
    lv_scr_load(scr_clock);
    pump(10);

    CHECK(g_clock_cal != NULL, "clock screen has a calendar widget");
    lv_obj_t *bm = cal_btnmatrix();
    CHECK(bm != NULL, "calendar contains a day-grid btnmatrix");

    /* the calendar's shown month must be the current month */
    time_t now = time(NULL); struct tm tmv; localtime_r(&now, &tmv);
    const lv_calendar_date_t *showed = lv_calendar_get_showed_date(g_clock_cal);
    CHECK(showed && showed->year == (uint32_t)tmv.tm_year + 1900 &&
          showed->month == (uint32_t)tmv.tm_mon + 1,
          "calendar initially shows the current month");

    /* tap the centre of a mid-grid day cell (col 3, row 3 of 7x7:
     * row 0 is weekday names, rows 1..6 are days, so this is always
     * a real day of the shown month). The tap goes through the real
     * LVGL event path: btnmatrix press -> calendar VALUE_CHANGED ->
     * cal_value_cb -> g_sel_date. */
    int sy = -1, sm = -1, sd = -1;
    clock_selected_ymd(&sy, &sm, &sd);
    if (bm) {
        lv_area_t ba; lv_obj_get_coords(bm, &ba);
        int cw = (int)(ba.x2 - ba.x1 + 1) / 7;
        int ch = (int)(ba.y2 - ba.y1 + 1) / 7;
        int tx = (int)ba.x1 + 3 * cw + cw / 2;
        int ty = (int)ba.y1 + 3 * ch + ch / 2;
        tap(tx, ty);
        int y2, m2, d2;
        clock_selected_ymd(&y2, &m2, &d2);
        CHECK(y2 == (int)tmv.tm_year + 1900 && m2 == (int)tmv.tm_mon + 1 &&
              d2 >= 1 && d2 <= 31,
              "real calendar tap selects a valid date in the shown month");
        /* the tap must land on the intended cell, not a neighbour */
        uint16_t sel = lv_btnmatrix_get_selected_btn(bm);
        CHECK(sel == 3 * 7 + 3, "btnmatrix selected button is the tapped cell (row 3, col 3)");
        sy = y2; sm = m2; sd = d2;
    }

    /* hour/minute rollers feed the command exactly as set_time_btn_cb
     * reads them (selected string -> atoi). 23:59 stays 23:59 (24h). */
    lv_roller_set_selected(g_roll_h, 23, LV_ANIM_OFF);
    lv_roller_set_selected(g_roll_mi, 59, LV_ANIM_OFF);
    pump(10);
    char hb[8], mib[8];
    lv_roller_get_selected_str(g_roll_h, hb, sizeof(hb));
    lv_roller_get_selected_str(g_roll_mi, mib, sizeof(mib));
    CHECK(strcmp(hb, "23") == 0 && strcmp(mib, "59") == 0,
          "rollers read back 23:59");
    char expect[160];
    snprintf(expect, sizeof(expect), "date -s \"%04d-%02d-%02d 23:59:00\" 2>&1", sy, sm, sd);
    clock_build_date_cmd(cmd, sizeof(cmd), sy, sm, sd, atoi(hb), atoi(mib));
    CHECK(strcmp(cmd, expect) == 0,
          "selected date + 23:59 rollers build the apply command");

    lv_roller_set_selected(g_roll_h, 8, LV_ANIM_OFF);
    lv_roller_set_selected(g_roll_mi, 5, LV_ANIM_OFF);
    pump(10);
    lv_roller_get_selected_str(g_roll_h, hb, sizeof(hb));
    lv_roller_get_selected_str(g_roll_mi, mib, sizeof(mib));
    snprintf(expect, sizeof(expect), "date -s \"%04d-%02d-%02d 08:05:00\" 2>&1", sy, sm, sd);
    clock_build_date_cmd(cmd, sizeof(cmd), sy, sm, sd, atoi(hb), atoi(mib));
    CHECK(strcmp(cmd, expect) == 0,
          "morning time stays 08:05 in the command (24h, no AM/PM)");

    /* ---- part 3: wp_ap_url() + the wallpaper status line ---- */
    char ip[64];
    int has_wlan0 = wp_ap_url(ip, sizeof(ip));
    lv_scr_load(scr_wp);
    pump(10);
    g_ap_on = 1;
    ui_poll_cb(NULL); pump(10);
    ui_poll_cb(NULL); pump(10);
    const char *st = lv_label_get_text(g_wp_status);
    if (has_wlan0) {
        CHECK(strcmp(ip, "192.168.10.1") == 0,
              "wp_ap_url reads the live wlan0 address (192.168.10.1 in the test netns)");
        char want[128];
        snprintf(want, sizeof(want), "手动连接：http://%s:8080", ip);
        CHECK(st && strstr(st, want) != NULL,
              "AP-mode status line shows the manual URL with the live IP and :8080");
        CHECK(st && strstr(st, "192.168.10.1") != NULL && strstr(st, ":8080") != NULL,
              "manual URL keeps :8080 (upload server port, not the bare IP)");
    } else {
        printf("NOTE: no wlan0 on this host -- exercising the negative path\n");
        CHECK(!has_wlan0, "wp_ap_url returns 0 when there is no wlan0");
        CHECK(st == NULL || strstr(st, "手动连接") == NULL,
              "without wlan0 the status line has no manual URL (no stale/hardcoded address)");
    }
    g_ap_on = 0;

    if (failures) printf("CLOCK_AP TEST: %d FAILURES\n", failures);
    else printf("CLOCK_AP TEST: all checks passed\n");
    return failures ? 1 : 0;
}
