/* Host test for v2.1 home screen (ui_time.c) -- real LVGL 8.3 + fake
 * pointer indev. Checks, with no fbdev/evdev/board:
 *  - tap anywhere does NOT open the menu; it shows the bottom hint
 *    "从右边缘左滑进入菜单" for 3s, then the hint hides again
 *  - a swipe starting at the right edge (x >= 760) moving left opens
 *    the menu; the same swipe starting mid-screen does NOT
 *  - all five time/date positions (scrim geometry + visibility +
 *    top-row font), via home_apply_time_pos()
 *  - position 不显示 hides the time/date; a tap reveals them (centred)
 *    for 3s, then they hide again
 *  - the scrim + the two shadow labels exist and the shadows track the
 *    same text as the real labels
 *  - the old per-screen 截图 button and the static "点屏幕…" hint are gone
 * Build: gcc -O1 -g -I. -Isrc test/test_home.c $(ls src/*.c | grep -v main.c)
 *        $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c
 *        lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm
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
static void move_to(int x, int y) { stage_pt.x = x; stage_pt.y = y; pump(8); }
static void release(void) { stage_state = LV_INDEV_STATE_REL; pump(8); }
static void swipe(int x0, int y0, int x1, int y1)
{
    press(x0, y0);
    move_to((x0 + x1) / 2, (y0 + y1) / 2);
    move_to(x1, y1);
    release();
    pump(5);
}
static void tap(int x, int y) { press(x, y); release(); pump(5); }

/* the transient hint label on scr_time (bottom centre) */
static lv_obj_t *home_hint_label(void)
{
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(scr_time); i++) {
        lv_obj_t *c = lv_obj_get_child(scr_time, i);
        if (!lv_obj_check_type(c, &lv_label_class)) continue;
        const char *t = lv_label_get_text(c);
        if (t && strcmp(t, "从右边缘左滑进入菜单") == 0) return c;
    }
    return NULL;
}
static int time_visible(void)
{
    return g_time_scrim && !lv_obj_has_flag(g_time_scrim, LV_OBJ_FLAG_HIDDEN) &&
           !lv_obj_has_flag(g_time_label, LV_OBJ_FLAG_HIDDEN);
}

int main(void)
{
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
    lv_scr_load(scr_time);
    pump(10);
    /* one poll tick fills the date label + shadows from the clock */
    ui_poll_cb(NULL); ui_poll_cb(NULL); pump(5);

    /* --- scrim + shadows exist, shadows track the labels --- */
    CHECK(g_time_scrim != NULL, "home scrim object exists");
    CHECK(g_time_label_shadow != NULL && g_date_label_shadow != NULL, "home shadow labels exist");
    CHECK(strcmp(lv_label_get_text(g_time_label_shadow), lv_label_get_text(g_time_label)) == 0,
          "time shadow text matches the time label");
    CHECK(strcmp(lv_label_get_text(g_date_label_shadow), lv_label_get_text(g_date_label)) == 0,
          "date shadow text matches the date label");
    CHECK(g_time_label && lv_label_get_text(g_time_label)[0] != 0, "time label shows the time");
    CHECK(g_date_label && strstr(lv_label_get_text(g_date_label), "年") != NULL, "date label shows the date");

    /* --- the old per-screen screenshot button + static hint are gone --- */
    int found_shot = 0, found_old_hint = 0;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(scr_time); i++) {
        lv_obj_t *c = lv_obj_get_child(scr_time, i);
        lv_area_t a; lv_obj_get_coords(c, &a);
        if (a.x1 == 700 && a.y1 == 8) found_shot = 1;
        if (lv_obj_check_type(c, &lv_label_class)) {
            const char *t = lv_label_get_text(c);
            if (t && strcmp(t, "点屏幕或右边缘左滑进入菜单") == 0) found_old_hint = 1;
        }
    }
    CHECK(!found_shot, "v2.1: no per-screen 截图 button on home (700,8)");
    CHECK(!found_old_hint, "v2.1: no static '点屏幕…' hint on home (tap-to-menu is gone)");

    /* --- tap does NOT open the menu; it shows the hint for 3s --- */
    lv_obj_t *hint = home_hint_label();
    CHECK(hint != NULL, "transient hint label exists on home");
    CHECK(hint && lv_obj_has_flag(hint, LV_OBJ_FLAG_HIDDEN), "hint starts hidden");
    tap(400, 300);
    CHECK(lv_scr_act() == scr_time, "tap on home does NOT open the menu");
    CHECK(hint && !lv_obj_has_flag(hint, LV_OBJ_FLAG_HIDDEN), "tap shows the hint");
    sleep(1);
    ui_poll_cb(NULL); pump(5);
    CHECK(hint && !lv_obj_has_flag(hint, LV_OBJ_FLAG_HIDDEN), "hint still visible after 1s");
    sleep(3);   /* past the 3s deadline */
    ui_poll_cb(NULL); pump(5);
    CHECK(hint && lv_obj_has_flag(hint, LV_OBJ_FLAG_HIDDEN), "hint hides again after 3s");

    /* --- mid-screen swipe left does NOT open the menu --- */
    swipe(400, 300, 300, 300);
    CHECK(lv_scr_act() == scr_time, "left swipe starting mid-screen does NOT open the menu");
    /* --- right-edge swipe left DOES --- */
    swipe(780, 300, 700, 300);
    CHECK(lv_scr_act() == scr_menu, "left swipe starting at x=780 opens the menu");
    lv_scr_load(scr_time); pump(5);
    /* a short right-edge swipe (< 60px) does NOT */
    swipe(780, 300, 740, 300);
    CHECK(lv_scr_act() == scr_time, "short right-edge swipe (40px) does NOT open the menu");
    /* a right-edge swipe that drifts vertically too much does NOT */
    swipe(780, 300, 700, 380);
    CHECK(lv_scr_act() == scr_time, "right-edge swipe with 80px vertical drift does NOT open the menu");

    /* --- all five positions --- */
    struct { int pos; int sx, sy, sw, sh; int hidden; const char *name; } cases[] = {
        { 1, 170, 140, 460, 180, 0, "居中" },
        { 2, 12, 372, 420, 96, 0, "左下" },
        { 3, 368, 372, 420, 96, 0, "右下" },
        { 4, 0, 0, 800, 40, 0, "顶部" },
        { 0, 0, 0, 0, 0, 1, "不显示" },
    };
    for (size_t k = 0; k < sizeof(cases) / sizeof(cases[0]); k++) {
        g_time_pos = cases[k].pos;
        home_apply_time_pos();
        pump(10);   /* coords settle on the 30ms refresh cycle -- see test_toast.c */
        if (cases[k].hidden) {
            CHECK(!time_visible(), "position 不显示 hides time/date");
        } else {
            lv_area_t sa; lv_obj_get_coords(g_time_scrim, &sa);
            char msg[128];
            snprintf(msg, sizeof(msg), "position %s: scrim at (%d,%d) %dx%d",
                     cases[k].name, cases[k].sx, cases[k].sy, cases[k].sw, cases[k].sh);
            CHECK(sa.x1 == cases[k].sx && sa.y1 == cases[k].sy &&
                  lv_area_get_width(&sa) == cases[k].sw &&
                  lv_area_get_height(&sa) == cases[k].sh, msg);
            CHECK(time_visible(), "position != hidden: time/date visible");
        }
        if (cases[k].pos == 4) {
            CHECK(lv_obj_get_style_text_font(g_time_label, 0) == &lv_font_montserrat_28,
                  "position 顶部: time label uses the 28px font");
        }
        if (cases[k].pos == 1) {
            CHECK(lv_obj_get_style_text_font(g_time_label, 0) == &lv_font_montserrat_48,
                  "position 居中: time label uses the 48px font");
        }
    }

    /* --- hidden + tap reveals for 3s, then hides again --- */
    g_time_pos = 0;
    home_apply_time_pos();
    CHECK(!time_visible(), "hidden: time/date hidden before the tap");
    tap(400, 300);
    CHECK(time_visible(), "hidden + tap: time/date temporarily revealed");
    CHECK(hint && !lv_obj_has_flag(hint, LV_OBJ_FLAG_HIDDEN), "hidden + tap: hint also shown");
    /* revealed in the centre position (coords need a refresh cycle) */
    pump(10);
    lv_area_t sa; lv_obj_get_coords(g_time_scrim, &sa);
    CHECK(sa.x1 == 170 && sa.y1 == 140, "hidden + tap: revealed centred (scrim 170,140)");
    sleep(1);
    ui_poll_cb(NULL); pump(5);
    CHECK(time_visible(), "reveal still visible after 1s");
    sleep(3);
    ui_poll_cb(NULL); pump(5);
    CHECK(!time_visible(), "reveal hides again after 3s");
    CHECK(hint && lv_obj_has_flag(hint, LV_OBJ_FLAG_HIDDEN), "hint hides again after the reveal ends");

    printf(failures ? "HOME TEST: %d FAILURES\n" : "HOME TEST: all checks passed\n", failures);
    return failures ? 1 : 0;
}
