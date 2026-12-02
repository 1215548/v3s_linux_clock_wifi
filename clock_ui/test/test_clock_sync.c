/* Host test for v2.2 (item 1) time settings -- real LVGL 8.3 + fake
 * pointer indev + fake system time (LD_PRELOAD test/fake_time.c,
 * FAKE_TIME_EPOCH, TZ=UTC). Checks:
 *  - on ENTERING the time-setting screen, the calendar (showed +
 *    selected date), the hour/minute rollers and the year label
 *    follow the live system time (entry refresh)
 *  - after an NTP sync completes while the screen is shown
 *    (g_ntp_status becomes "NTP 同步成功..."), the widgets follow
 *    the NEW system time (sync refresh)
 *  - a FAILED sync does NOT refresh (the clock did not move)
 *  - merely letting time pass while staying on the screen does NOT
 *    refresh (no continuous overwrite -- a selection in progress
 *    must not be clobbered)
 *  - the year -/+ buttons step the selected year keeping month/day
 *    (2027-06-20 -1 -> 2026-06-20), the calendar + label follow
 *  - Feb 29 clamps to Feb 28 on a non-leap year (2028-02-29 +1 ->
 *    2029-02-28); stepping back keeps 28 (the 29 is lost)
 *  - year clamps at 2024 / 2035 (the old roller range)
 * The test never calls set_time_btn_cb (it runs `date -s`); the
 * NTP thread itself is not run -- g_ntp_status is written directly
 * to simulate a completed sync, which is the input ui_poll_cb reads.
 * Build: gcc -O1 -g -I. -Isrc test/test_clock_sync.c $(ls src/*.c | grep -v main.c)
 *        $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c
 *        lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm
 *        + gcc -O1 -shared -fPIC test/fake_time.c -o /tmp/fake_time.so
 * Run:   TZ=UTC LD_PRELOAD=/tmp/fake_time.so /tmp/test_clock_sync
 * Exit 0 = all checks pass. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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
static void tap(int x, int y) { press(x, y); release(); pump(5); }

/* fake-time epochs (UTC, verified with `date -d`): */
#define T1   1796126400L   /* 2026-12-01 12:00 */
#define T2   1805099400L   /* 2027-03-15 08:30 */
#define T3   1813517100L   /* 2027-06-20 18:45 */
#define LEAP 1835438400L   /* 2028-02-29 12:00 (leap year) */
#define HI   2064312000L   /* 2035-06-01 12:00 (year max) */
#define LO   1705320000L   /* 2024-01-15 12:00 (year min) */

static void set_fake_time(long epoch)
{
    char b[32];
    snprintf(b, sizeof(b), "%ld", epoch);
    setenv("FAKE_TIME_EPOCH", b, 1);
}

/* read the widgets back: showed date, selected date, rollers, label */
static void read_widgets(int *sy, int *sm, int *sd, int *sel_y, int *sel_m, int *sel_d,
                         int *hh, int *mm, char *yl, size_t yln)
{
    const lv_calendar_date_t *d = lv_calendar_get_showed_date(g_clock_cal);
    *sy = (int)d->year; *sm = (int)d->month; *sd = (int)d->day;
    clock_selected_ymd(sel_y, sel_m, sel_d);
    *hh = (int)lv_roller_get_selected(g_roll_h);
    *mm = (int)lv_roller_get_selected(g_roll_mi);
    snprintf(yl, yln, "%s", lv_label_get_text(g_clock_year_label));
}

static void check_widgets(int ey, int em, int ed, int eh, int emi, const char *what)
{
    int sy, sm, sd, sel_y, sel_m, sel_d, hh, mm;
    char yl[32];
    read_widgets(&sy, &sm, &sd, &sel_y, &sel_m, &sel_d, &hh, &mm, yl, sizeof(yl));
    char msg[256], want_yl[32];
    snprintf(want_yl, sizeof(want_yl), "%d年", ey);
    /* NOTE: the showed date's day is always 1 -- lv_calendar_set_showed_date
     * forces showed_date.day = 1; only year+month are meaningful there.
     * The SELECTED date (g_sel_date) carries the real day. */
    snprintf(msg, sizeof(msg), "%s: showed %04d-%02d (want %04d-%02d)",
             what, sy, sm, ey, em);
    CHECK(sy == ey && sm == em, msg);
    snprintf(msg, sizeof(msg), "%s: selected %04d-%02d-%02d (want %04d-%02d-%02d)",
             what, sel_y, sel_m, sel_d, ey, em, ed);
    CHECK(sel_y == ey && sel_m == em && sel_d == ed, msg);
    snprintf(msg, sizeof(msg), "%s: rollers %02d:%02d (want %02d:%02d)",
             what, hh, mm, eh, emi);
    CHECK(hh == eh && mm == emi, msg);
    snprintf(msg, sizeof(msg), "%s: year label '%s' (want '%s')", what, yl, want_yl);
    CHECK(strcmp(yl, want_yl) == 0, msg);
}

/* find a top-level button on scr_clock by its label text */
static lv_obj_t *find_btn(const char *label)
{
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(scr_clock); i++) {
        lv_obj_t *c = lv_obj_get_child(scr_clock, i);
        if (!lv_obj_check_type(c, &lv_btn_class)) continue;
        if (lv_obj_get_child_cnt(c) < 1) continue;
        lv_obj_t *l = lv_obj_get_child(c, 0);
        if (l && strcmp(lv_label_get_text(l), label) == 0) return c;
    }
    return NULL;
}

static void tap_btn(lv_obj_t *b)
{
    lv_area_t a;
    lv_obj_get_coords(b, &a);
    tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2);
}

int main(void)
{
    setenv("TZ", "UTC", 1);
    tzset();
    set_fake_time(T1);
    mkdir("/data", 0777);
    mkdir("/data/wallpaper", 0777);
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

    ui_config_load();
    build_boot(); build_conn(); build_time(); build_menu();
    build_net(); build_wp(); build_comms(); build_nes();
    build_dev(); build_clock();
    toast_init();
    pump(10);

    lv_obj_t *minus = find_btn("年 -"), *plus = find_btn("年 +");
    CHECK(minus != NULL, "year - button exists");
    CHECK(plus != NULL, "year + button exists");

    /* --- entry refresh: widgets follow the system time on entry --- */
    lv_scr_load(scr_clock); pump(5);
    ui_poll_cb(NULL);   /* prime: returns at the boot_started guard */
    ui_poll_cb(NULL);   /* entry: last_scr NULL -> scr_clock, refresh */
    check_widgets(2026, 12, 1, 12, 0, "entry at T1 (2026-12-01 12:00)");

    /* --- entry refresh after the clock moved --- */
    set_fake_time(T2);
    lv_scr_load(scr_time); pump(5); ui_poll_cb(NULL);
    lv_scr_load(scr_clock); pump(5); ui_poll_cb(NULL);
    check_widgets(2027, 3, 15, 8, 30, "re-entry at T2 (2027-03-15 08:30)");

    /* --- no continuous overwrite while staying on the screen --- */
    set_fake_time(T3);
    ui_poll_cb(NULL); ui_poll_cb(NULL); ui_poll_cb(NULL);
    check_widgets(2027, 3, 15, 8, 30, "still T2 after time moved to T3 with no entry/sync");

    /* --- NTP sync completion refreshes while shown --- */
    pthread_mutex_lock(&g_lock);
    snprintf(g_ntp_status, sizeof(g_ntp_status), "NTP 同步成功（ntp.aliyun.com）");
    pthread_mutex_unlock(&g_lock);
    ui_poll_cb(NULL);
    check_widgets(2027, 6, 20, 18, 45, "after NTP sync success at T3 (2027-06-20 18:45)");
    CHECK(strstr(lv_label_get_text(g_ntp_label), "NTP 同步成功") != NULL,
          "NTP label shows the success text");

    /* --- a FAILED sync does not refresh --- */
    set_fake_time(T3 + 86400);   /* a day later, but the sync failed */
    pthread_mutex_lock(&g_lock);
    snprintf(g_ntp_status, sizeof(g_ntp_status), "NTP 同步失败：三个服务器都无响应");
    pthread_mutex_unlock(&g_lock);
    ui_poll_cb(NULL);
    check_widgets(2027, 6, 20, 18, 45, "failed NTP sync leaves widgets at T3");

    /* --- year -/+ buttons (at T3 = 2027-06-20) --- */
    tap_btn(minus);
    check_widgets(2026, 6, 20, 18, 45, "year - : 2027-06-20 -> 2026-06-20");
    tap_btn(plus); tap_btn(plus);
    check_widgets(2028, 6, 20, 18, 45, "year + x2: 2026-06-20 -> 2028-06-20");

    /* --- Feb 29 clamps to Feb 28 on a non-leap year --- */
    set_fake_time(LEAP);
    lv_scr_load(scr_time); pump(5); ui_poll_cb(NULL);
    lv_scr_load(scr_clock); pump(5); ui_poll_cb(NULL);
    check_widgets(2028, 2, 29, 12, 0, "re-entry at leap day 2028-02-29");
    tap_btn(plus);
    check_widgets(2029, 2, 28, 12, 0, "year + from 2028-02-29 clamps to 2029-02-28");
    tap_btn(minus);
    check_widgets(2028, 2, 28, 12, 0, "year - back keeps 28 (the 29 is lost)");

    /* --- year clamps at 2024 / 2035 --- */
    set_fake_time(HI);
    lv_scr_load(scr_time); pump(5); ui_poll_cb(NULL);
    lv_scr_load(scr_clock); pump(5); ui_poll_cb(NULL);
    check_widgets(2035, 6, 1, 12, 0, "re-entry at 2035-06-01");
    tap_btn(plus);
    check_widgets(2035, 6, 1, 12, 0, "year + at 2035 stays 2035");
    set_fake_time(LO);
    lv_scr_load(scr_time); pump(5); ui_poll_cb(NULL);
    lv_scr_load(scr_clock); pump(5); ui_poll_cb(NULL);
    check_widgets(2024, 1, 15, 12, 0, "re-entry at 2024-01-15");
    tap_btn(minus);
    check_widgets(2024, 1, 15, 12, 0, "year - at 2024 stays 2024");

    printf(failures ? "CLOCK_SYNC TEST: %d FAILURES\n" : "CLOCK_SYNC TEST: all checks passed\n", failures);
    return failures ? 1 : 0;
}
