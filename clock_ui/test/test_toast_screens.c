/* Host test for v2.2 (item 5) toast on the nine sub-screens -- real LVGL
 * 8.3 + fake pointer indev. Checks, with no fbdev/evdev/board:
 *  - a top-strip downward swipe opens the toast on EVERY one of the
 *    nine screens (net / wp / comms / nes / dev / clock, plus the
 *    v2.12 games screens: select / gomoku / sudoku); baseline (v2.1):
 *    scr_nes has no gesture handler attached at all, so it must FAIL
 *    there before the fix
 *  - a tap on the bottom-right 返回菜单 button still returns to the
 *    menu and does NOT open the toast (tap-vs-swipe discrimination)
 *  - v2.4: a swipe starting ON the (moved) back button does NOT open
 *    the toast -- it starts at y 434..474, far below the 48px strip,
 *    so the show condition can never see it (the v2.2 version of this
 *    check asserted the opposite: the button then covered x 8..138
 *    of the top strip, so without bubbling such a swipe never reached
 *    the screen handler)
 *  - the blocking rules still hold on these screens: keyboard visible
 *    (net) blocks, open dropdown (wp) blocks; swipe-up hides the
 *    toast, tap outside hides it
 * Build: gcc -O1 -g -I. -Isrc test/test_toast_screens.c $(ls src/*.c | grep -v main.c)
 *        $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c
 *        lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm
 * Exit 0 = all checks pass. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "common.h"
#include "ui_games.h"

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

static void dismiss(void)
{
    /* hide via swipe-up on the toast panel itself -- the panel always
     * owns that gesture. (A tap at (400,300) would NOT do: on net/wp/
     * nes it lands on the scan/image/game list, which does not bubble
     * to the screen handler.)
     * v2.3: start at (650,50), NOT (400,50) -- (400,50) now lands on
     * the orientation dropdown (388..520, 28..68), and a swipe starting
     * on a clickable widget goes to the widget, not the toast.
     * v2.9: (650,50) now lands on the colour dropdown (528..660,
     * 28..68), but the toast dropdowns carry EVENT_BUBBLE, so the
     * swipe still reaches the panel handler and dismisses the toast. */
    if (toast_is_open()) swipe(650, 50, 650, 5);
}

int main(void)
{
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
    build_dev(); build_clock(); build_audio(); build_rec(); build_mp3(); ui_games_build();
    toast_init();
    pump(10);

    /* --- top-strip swipe opens the toast on each of the twelve screens --- */
    /* v2.18: +2 (咪头测试, MP3播放). */
    /* v2.9: the back button centre is per-screen -- 网络设置 moved to
     * (662,100) (centre 727,122), the other five stay bottom-right
     * (centre 727,454). */
    struct { lv_obj_t *scr; const char *name; int bcx, bcy; } screens[] = {
        { scr_net, "网络设置", 727, 122 },
        { scr_wp, "壁纸设置", 727, 454 },
        { scr_comms, "系统说明", 727, 454 },
        { scr_nes, "Nes游戏列表", 727, 454 },
        { scr_dev, "设备详情", 727, 454 },
        { scr_clock, "时间设置", 727, 454 },
        { scr_games, "益智游戏选择", 727, 454 },
        { scr_audio, "音频设置", 727, 454 },
        { scr_rec, "咪头测试", 727, 454 },
        { scr_mp3, "MP3播放", 727, 454 },
        { scr_gomoku, "五子棋", 727, 454 },
        { scr_sudoku, "数独", 727, 454 },
    };
    for (size_t i = 0; i < sizeof(screens) / sizeof(screens[0]); i++) {
        lv_scr_load(screens[i].scr); pump(10);
        char msg[128];
        CHECK(!toast_is_open(), "toast starts closed on entry");
        swipe(400, 10, 400, 70);
        snprintf(msg, sizeof(msg), "top-strip swipe (400,10->70) opens the toast on %s",
                 screens[i].name);
        CHECK(toast_is_open(), msg);
        /* hide again via swipe-up, so the next screen starts clean
         * (v2.3: (650,50), not (400,50) -- that point is now on the
         * orientation dropdown; v2.9: it is on the colour dropdown,
         * which bubbles -- see dismiss()). */
        swipe(650, 50, 650, 5);
        snprintf(msg, sizeof(msg), "swipe up hides the toast on %s", screens[i].name);
        CHECK(!toast_is_open(), msg);
    }

    /* --- v2.4: a swipe starting ON the (moved) back button does NOT
     * open the toast -- the button is at the bottom-right (662..792,
     * 434..474), so the press starts far below the 48px strip and the
     * show condition can never see it. (A downward swipe from there
     * is impossible anyway: only 6px to the bottom edge.)
     * v2.9: 网络设置's button is at (662,100) instead -- still far
     * below the strip, same rule. */
    for (size_t i = 0; i < sizeof(screens) / sizeof(screens[0]); i++) {
        lv_scr_load(screens[i].scr); pump(10);
        swipe(screens[i].bcx, screens[i].bcy, screens[i].bcx, screens[i].bcy - 54);   /* starts on 返回菜单, upward */
        char msg[128];
        snprintf(msg, sizeof(msg), "swipe starting on the back button does NOT open the toast on %s",
                 screens[i].name);
        CHECK(!toast_is_open(), msg);
    }

    /* --- tap on the back button still returns to the menu, no toast --- */
    for (size_t i = 0; i < sizeof(screens) / sizeof(screens[0]); i++) {
        lv_scr_load(screens[i].scr); pump(10);
        tap(screens[i].bcx, screens[i].bcy);   /* centre of 返回菜单 (per-screen, v2.9) */
        char msg[128];
        snprintf(msg, sizeof(msg), "tap on 返回菜单 returns to the menu from %s",
                 screens[i].name);
        CHECK(lv_scr_act() == scr_menu, msg);
        snprintf(msg, sizeof(msg), "tap on 返回菜单 does NOT open the toast (%s)",
                 screens[i].name);
        CHECK(!toast_is_open(), msg);
    }

    /* --- blocking rules still hold on these screens --- */
    lv_scr_load(scr_net); pump(5);
    lv_obj_clear_flag(g_pass_kb, LV_OBJ_FLAG_HIDDEN);   /* simulate typing */
    pump(5);
    swipe(400, 10, 400, 70);
    CHECK(!toast_is_open(), "top-strip swipe blocked while the net keyboard is visible");
    lv_obj_add_flag(g_pass_kb, LV_OBJ_FLAG_HIDDEN);
    pump(5);
    swipe(400, 10, 400, 70);
    CHECK(toast_is_open(), "top-strip swipe works once the keyboard is hidden");
    dismiss();

    lv_scr_load(scr_wp); pump(5);
    lv_obj_t *src_dd = NULL;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(scr_wp); i++) {
        lv_obj_t *c = lv_obj_get_child(scr_wp, i);
        if (lv_obj_check_type(c, &lv_dropdown_class)) { src_dd = c; break; }
    }
    CHECK(src_dd != NULL, "wallpaper source dropdown found");
    tap(210, 86);   /* open the source dropdown */
    lv_obj_t *src_list = lv_dropdown_get_list(src_dd);
    CHECK(src_list && !lv_obj_has_flag(src_list, LV_OBJ_FLAG_HIDDEN),
          "source dropdown list is open");
    swipe(400, 10, 400, 70);
    CHECK(!toast_is_open(), "top-strip swipe blocked while a dropdown is open");
    swipe(400, 10, 400, 70);   /* the blocked swipe defocus-closed it */
    CHECK(toast_is_open(), "top-strip swipe works once the dropdown is closed");
    dismiss();

    /* --- tap outside hides (on a sub-screen, not just home) --- */
    lv_scr_load(scr_dev); pump(5);
    swipe(400, 10, 400, 70);
    CHECK(toast_is_open(), "toast open on 设备详情 for the tap-outside check");
    tap(400, 300);
    CHECK(!toast_is_open(), "tap outside hides the toast on 设备详情");

    printf(failures ? "TOAST_SCREENS TEST: %d FAILURES\n" : "TOAST_SCREENS TEST: all checks passed\n", failures);
    return failures ? 1 : 0;
}
