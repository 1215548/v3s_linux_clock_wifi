/* Host test for v2.4 (item 2) -- the 返回菜单 button moved to the
 * bottom-right corner. Checks, with no fbdev/evdev/board:
 *  - on every sub-screen the button is at its expected rect (five
 *    screens: (662,434)-(791,473) bottom-right, 8px right / 6px bottom
 *    margin, 130x40, never shrunk below tap size; v2.9: 网络设置 is
 *    the exception -- (662,100)-(791,143), same row as 扫描热点, so
 *    the password keyboard can no longer cover it)
 *  - NO other clickable object on the screen overlaps that rect
 *    (bounding-box audit over the whole screen subtree, hidden objects
 *    skipped -- a hidden object cannot be hit; the button's own label
 *    child and the screen itself are excluded)
 *  - LVGL's own hit-test at the button centre returns the button,
 *    and a tap there returns to the menu
 * The three screens whose bottom-right content used to reach into the
 * rect (系统说明 box, 设备详情 textarea, Nes游戏 list) were shortened
 * to end at y=420; this test is what proves the audit. (网络设置 has
 * no bottom-right control except the transient password keyboard,
 * which is hidden here -- v2.9 moved the button out of its way.)
 * Build: gcc -O1 -g -I. -Isrc test/test_backbtn.c $(ls src/*.c | grep -v main.c)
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

/* v2.9: the expected button rect is per-screen (网络设置 moved to
 * the 扫描热点 row; the other five stay bottom-right). */
static int BB_X1, BB_Y1, BB_X2, BB_Y2;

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
    stage_state = LV_INDEV_STATE_PR; pump(8);
    stage_state = LV_INDEV_STATE_REL; pump(8);
}

/* is `o` the back button, or inside it? (The button's label child
 * overlaps the button by construction.) */
static int is_back_btn_tree(lv_obj_t *o, lv_obj_t *btn)
{
    while (o) {
        if (o == btn) return 1;
        o = lv_obj_get_parent(o);
    }
    return 0;
}

/* find the 返回菜单 button under `root`: a button whose first child
 * is a label with that text. */
static lv_obj_t *find_back_btn(lv_obj_t *root)
{
    if (!root) return NULL;
    if (lv_obj_check_type(root, &lv_btn_class) && lv_obj_get_child_cnt(root) > 0) {
        lv_obj_t *l = lv_obj_get_child(root, 0);
        if (lv_obj_check_type(l, &lv_label_class) &&
            strcmp(lv_label_get_text(l), "返回菜单") == 0)
            return root;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(root); i++) {
        lv_obj_t *f = find_back_btn(lv_obj_get_child(root, i));
        if (f) return f;
    }
    return NULL;
}

/* audit: count clickable, visible objects (other than the button tree
 * and the screen itself) whose coords intersect the button rect.
 * Reports the first offender's coords + class name. */
static int g_audit_bad = 0;
static char g_audit_first[256] = "";
static void audit_walk(lv_obj_t *o, lv_obj_t *scr, lv_obj_t *btn)
{
    if (!o) return;
    if (o != scr && !is_back_btn_tree(o, btn) &&
        lv_obj_has_flag(o, LV_OBJ_FLAG_CLICKABLE) &&
        !lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) {
        lv_area_t a;
        lv_obj_get_coords(o, &a);
        if (a.x1 <= BB_X2 && a.x2 >= BB_X1 && a.y1 <= BB_Y2 && a.y2 >= BB_Y1) {
            if (!g_audit_bad) {
                /* LVGL 8.3's lv_obj_class_t has no name field -- report
                 * coords + pointer instead. */
                snprintf(g_audit_first, sizeof(g_audit_first),
                         "offender (%d,%d)-(%d,%d) obj=%p",
                         (int)a.x1, (int)a.y1, (int)a.x2, (int)a.y2,
                         (void *)o);
            }
            g_audit_bad++;
        }
    }
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++)
        audit_walk(lv_obj_get_child(o, i), scr, btn);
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
    build_dev(); build_clock();
    pump(10);

    struct { lv_obj_t *scr; const char *name; int x1, y1, x2, y2, cx, cy; } screens[] = {
        { scr_net, "网络设置", 662, 100, 791, 143, 727, 122 },   /* v2.9: 扫描热点 row */
        { scr_wp, "壁纸设置", 662, 434, 791, 473, 727, 454 },
        { scr_comms, "系统说明", 662, 434, 791, 473, 727, 454 },
        { scr_nes, "Nes游戏列表", 662, 434, 791, 473, 727, 454 },
        { scr_dev, "设备详情", 662, 434, 791, 473, 727, 454 },
        { scr_clock, "时间设置", 662, 434, 791, 473, 727, 454 },
    };
    for (size_t i = 0; i < sizeof(screens) / sizeof(screens[0]); i++) {
        lv_obj_t *scr = screens[i].scr;
        BB_X1 = screens[i].x1; BB_Y1 = screens[i].y1;
        BB_X2 = screens[i].x2; BB_Y2 = screens[i].y2;
        lv_scr_load(scr); pump(10);
        char msg[256];
        lv_obj_t *btn = find_back_btn(scr);
        snprintf(msg, sizeof(msg), "back button exists on %s", screens[i].name);
        CHECK(btn != NULL, msg);
        if (!btn) continue;
        lv_area_t a;
        lv_obj_get_coords(btn, &a);
        snprintf(msg, sizeof(msg),
                 "back button at (%d,%d)-(%d,%d) on %s, got (%d,%d)-(%d,%d)",
                 BB_X1, BB_Y1, BB_X2, BB_Y2,
                 screens[i].name, (int)a.x1, (int)a.y1, (int)a.x2, (int)a.y2);
        CHECK(a.x1 == BB_X1 && a.y1 == BB_Y1 && a.x2 == BB_X2 && a.y2 == BB_Y2, msg);
        snprintf(msg, sizeof(msg), "back button is a direct child of the screen on %s",
                 screens[i].name);
        CHECK(lv_obj_get_parent(btn) == scr, msg);
        g_audit_bad = 0; g_audit_first[0] = 0;
        audit_walk(scr, scr, btn);
        snprintf(msg, sizeof(msg),
                 "no clickable object overlaps the back button on %s%s",
                 screens[i].name, g_audit_first[0] ? " -- " : "");
        if (g_audit_first[0]) strncat(msg, g_audit_first, sizeof(msg) - strlen(msg) - 1);
        CHECK(g_audit_bad == 0, msg);
        lv_point_t p = { screens[i].cx, screens[i].cy };
        snprintf(msg, sizeof(msg), "hit-test (%d,%d) -> back button on %s",
                 screens[i].cx, screens[i].cy, screens[i].name);
        CHECK(lv_indev_search_obj(scr, &p) == btn, msg);
        tap(screens[i].cx, screens[i].cy);
        snprintf(msg, sizeof(msg), "tap back button returns to the menu from %s",
                 screens[i].name);
        CHECK(lv_scr_act() == scr_menu, msg);
    }

    printf(failures ? "BACKBTN TEST: %d FAILURES\n" : "BACKBTN TEST: all checks passed\n", failures);
    return failures ? 1 : 0;
}
