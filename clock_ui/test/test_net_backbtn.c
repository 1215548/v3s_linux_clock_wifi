/* Host test for v2.9 -- 网络设置 返回菜单 moves to the 扫描热点 row.
 * Real LVGL 8.3 + fake pointer indev, no board.
 *
 * Checks:
 *  - the back button is at (662,100)-(791,143) 130x44, a direct child
 *    of scr_net -- the explicit exception to the v2.4 bottom-right rule
 *  - it sits on the same row as 扫描热点 (same y1=100, same height 44)
 *  - with the password keyboard open (y 300..480) the button is NOT
 *    covered: button bottom 143 < keyboard top 300, and LVGL's own
 *    hit-test at the button centre still returns the button
 *  - tapping it returns to the menu
 *  - the top 48px toast strip still opens the toast on this screen
 *    (keyboard hidden), so the move did not break the toast trigger
 * Build: see test/run_asan.sh. Run from the tree root, under unshare
 * tmpfs /data (so no host /data/chat.conf can leak in).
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
static void tap(int x, int y) { press(x, y); release(); pump(10); }
static void swipe(int x0, int y0, int x1, int y1)
{
    press(x0, y0);
    move_to((x0 + x1) / 2, (y0 + y1) / 2);
    move_to(x1, y1);
    release();
    pump(5);
}

static lv_obj_t *find_btn_by_label(lv_obj_t *root, const char *text)
{
    if (!root) return NULL;
    if (lv_obj_check_type(root, &lv_btn_class) && lv_obj_get_child_cnt(root) > 0) {
        lv_obj_t *l = lv_obj_get_child(root, 0);
        if (lv_obj_check_type(l, &lv_label_class) &&
            strcmp(lv_label_get_text(l), text) == 0)
            return root;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(root); i++) {
        lv_obj_t *f = find_btn_by_label(lv_obj_get_child(root, i), text);
        if (f) return f;
    }
    return NULL;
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
    build_menu();
    build_net();
    toast_init();
    lv_scr_load(scr_net);
    pump(10);

    lv_obj_t *back = find_btn_by_label(scr_net, "返回菜单");
    lv_obj_t *scan = find_btn_by_label(scr_net, "扫描热点");
    CHECK(back != NULL, "返回菜单 button exists on 网络设置");
    CHECK(scan != NULL, "扫描热点 button exists on 网络设置");
    {
        lv_area_t a, s;
        lv_obj_get_coords(back, &a);
        CHECK(a.x1 == 662 && a.y1 == 100 && a.x2 == 791 && a.y2 == 143,
              "back button at (662,100)-(791,143) 130x44 (v2.9, not bottom-right)");
        CHECK(lv_obj_get_parent(back) == scr_net, "back button is a direct child of the screen");
        lv_obj_get_coords(scan, &s);
        CHECK(s.y1 == 100 && lv_area_get_height(&s) == 44,
              "扫描热点 is on the same row (y1=100, h=44)");
        CHECK(a.y1 == s.y1 && lv_area_get_height(&a) == lv_area_get_height(&s),
              "back button shares the 扫描热点 row height");
    }

    /* --- keyboard open must NOT cover the button (v2.4 known bug) --- */
    CHECK(g_pass_kb != NULL, "net password keyboard exists");
    lv_obj_clear_flag(g_pass_kb, LV_OBJ_FLAG_HIDDEN);   /* simulate typing */
    pump(5);
    {
        lv_area_t ka, ba;
        lv_obj_get_coords(g_pass_kb, &ka);
        lv_obj_get_coords(back, &ba);
        char msg[200];
        snprintf(msg, sizeof(msg),
                 "keyboard (%d,%d)-(%d,%d) does not overlap back button (%d,%d)-(%d,%d)",
                 (int)ka.x1, (int)ka.y1, (int)ka.x2, (int)ka.y2,
                 (int)ba.x1, (int)ba.y1, (int)ba.x2, (int)ba.y2);
        CHECK(ka.y1 > ba.y2, msg);
        lv_point_t p = { 727, 122 };
        CHECK(lv_indev_search_obj(scr_net, &p) == back,
              "hit-test (727,122) -> back button even with the keyboard open");
    }
    lv_obj_add_flag(g_pass_kb, LV_OBJ_FLAG_HIDDEN);
    pump(5);

    /* --- tap returns to the menu --- */
    tap(727, 122);
    CHECK(lv_scr_act() == scr_menu, "tap back button returns to the menu");

    /* --- top 48px toast strip still works on this screen --- */
    lv_scr_load(scr_net); pump(10);
    CHECK(!toast_is_open(), "toast starts closed on 网络设置");
    swipe(400, 10, 400, 70);
    CHECK(toast_is_open(), "top-strip swipe opens the toast on 网络设置 (keyboard hidden)");

    printf(failures ? "NET BACKBTN TEST: %d FAILURES\n" : "NET BACKBTN TEST: all checks passed\n", failures);
    return failures ? 1 : 0;
}
