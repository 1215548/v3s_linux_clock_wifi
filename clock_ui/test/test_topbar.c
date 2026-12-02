/* Host hit-test for v2.0.2 mk_topbar() -- proves, with the real LVGL 8.3
 * indev code, that the "返回菜单" button is the topmost clickable object
 * at its own centre (v1.4 board bug: every tap on it did nothing), that
 * no bottom menu button exists any more (v1.9 item 1: mk_bottom_menu_btn
 * deleted), and that tapping the topbar blank area does NOT leave the
 * screen any more (v2.0.2 item 3: only the explicit back button returns
 * to the menu).
 * v2.1: the top-right "截图" button is GONE (screenshots moved to the
 * global toast) -- this test now proves it is absent and that its old
 * position hit-tests to the screen itself.
 * v2.4: the button moved to the BOTTOM-RIGHT corner (662,434)-(791,473),
 * clear of the 48px toast trigger strip -- all position / hit-test /
 * tap expectations move with it; the old top-left spot must now
 * hit-test to the screen itself.
 * No fbdev/evdev/board needed: dummy display + fake pointer indev.
 * Build: gcc -I. -Isrc test/test_topbar.c src/common.c src/screenshot.c
 *        <lvgl sources> lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm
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
static void tap(int x, int y)
{
    stage_pt.x = x; stage_pt.y = y;
    stage_state = LV_INDEV_STATE_PR; pump(10);
    stage_state = LV_INDEV_STATE_REL; pump(10);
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

    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x101418), 0);
    scr_menu = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr_menu, lv_color_hex(0x101418), 0);

    mk_topbar(scr, "时间设置");
    lv_scr_load(scr);
    pump(5);

    /* --- structural checks --- */
    lv_obj_t *bar = lv_obj_get_child(scr, 0);
    CHECK(bar != NULL, "topbar exists as first child of scr");
    CHECK(!lv_obj_has_flag(bar, LV_OBJ_FLAG_SCROLLABLE), "bar is NOT scrollable (v1.5 b)");
    CHECK(!lv_obj_has_flag(bar, LV_OBJ_FLAG_SCROLL_ELASTIC), "bar has no scroll-elastic flag");
    CHECK(!lv_obj_has_flag(bar, LV_OBJ_FLAG_CLICKABLE), "bar is NOT clickable (v2.0.2: no tap-to-menu)");
    /* the "返回菜单" button: direct child of scr, after the bar --
     * v2.4: bottom-right (662,434), not the old top-left (8,6). */
    lv_obj_t *top_btn = NULL, *shot_btn = NULL;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(scr); i++) {
        lv_obj_t *c = lv_obj_get_child(scr, i);
        lv_area_t a; lv_obj_get_coords(c, &a);
        if (a.x1 == 662 && a.y1 == 434) top_btn = c;
        if (a.x1 == 662 && a.y1 == 6) shot_btn = c;
    }
    CHECK(top_btn != NULL, "menu button found at (662,434) bottom-right, direct child of scr");
    CHECK(top_btn != NULL && lv_obj_get_parent(top_btn) == scr, "top menu button parent is scr, not the bar (v1.5 a)");
    CHECK(shot_btn == NULL, "v2.1: NO screenshot button at (662,6) any more (moved to the toast)");
    /* title label inside the bar: non-clickable, cannot cover the button */
    /* title label inside the bar: non-clickable, cannot cover the button */
    lv_obj_t *title = lv_obj_get_child(bar, 0);
    CHECK(title != NULL && !lv_obj_has_flag(title, LV_OBJ_FLAG_CLICKABLE), "title label is non-clickable (v1.5 c)");

    /* --- LVGL's own hit-test: lv_indev_search_obj is exactly what the
     * indev uses to pick the object under a touch point. --- */
    lv_point_t p;
    p.x = 727; p.y = 454;
    CHECK(lv_indev_search_obj(scr, &p) == top_btn, "hit-test (727,454) -> menu button (bottom-right centre)");
    p.x = 73; p.y = 26;
    CHECK(lv_indev_search_obj(scr, &p) == scr, "hit-test (73,26) -> scr itself (v2.4: old top-left spot is bar now)");
    p.x = 400; p.y = 26;
    CHECK(lv_indev_search_obj(scr, &p) == scr, "hit-test (400,26) -> scr itself (bar not clickable, v2.0.2)");
    p.x = 727; p.y = 26;
    CHECK(lv_indev_search_obj(scr, &p) == scr, "hit-test (727,26) -> scr itself (v2.1: screenshot button gone)");
    p.x = 400; p.y = 200;
    CHECK(lv_indev_search_obj(scr, &p) == scr, "hit-test (400,200) empty area -> scr itself, not menu");

    /* --- end-to-end: fake indev tap must actually switch screens --- */
    static lv_indev_drv_t indev_drv;
    lv_indev_drv_init(&indev_drv);
    indev_drv.type = LV_INDEV_TYPE_POINTER;
    indev_drv.read_cb = fake_read;
    lv_indev_drv_register(&indev_drv);

    lv_scr_load(scr); pump(5);
    tap(727, 454);
    CHECK(lv_scr_act() == scr_menu, "tap menu button (727,454) -> scr_menu shown");

    lv_scr_load(scr); pump(5);
    tap(73, 26);
    CHECK(lv_scr_act() == scr, "tap old top-left spot (73,26) -> stays on scr (v2.4: button moved)");

    lv_scr_load(scr); pump(5);
    tap(400, 26);
    CHECK(lv_scr_act() == scr, "tap bar outside button (400,26) -> stays on scr (v2.0.2: only the back button returns)");

    lv_scr_load(scr); pump(5);
    tap(400, 200);
    CHECK(lv_scr_act() == scr, "tap empty area (400,200) -> stays on scr");

    printf(failures ? "TOPBAR TEST: %d FAILURES\n" : "TOPBAR TEST: all checks passed\n", failures);
    return failures ? 1 : 0;
}
