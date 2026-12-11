/* Host test for v2.0 ring menu -- real LVGL 8.3 + fake pointer indev.
 * Checks, with no fbdev/evdev/board:
 *  - all 11 cards sit on the circle (distance from centre == R, +-2px)
 *  - the card nearest the top is the selected one (centre label matches)
 *  - dragging around the ring rotates it (rotation follows the finger)
 *  - release snaps the nearest card to the top (12 o'clock, +-2 deg)
 *  - a tap (no drag) on a card opens its screen; a drag ending on a
 *    card does NOT open anything; tapping the centre opens the selected
 *  - v2.1: R=175, cards 100x52, centre disk 160x90; the "菜单" title,
 *    the top-right screenshot button and the live touch readout are
 *    GONE (title/readout removed, screenshots moved to the toast).
 * Build: gcc -O1 -g -I. -Isrc test/test_ring.c src/common.c src/screenshot.c
 *        src/ui_menu.c <lvgl sources> lv_font_gb2312_16.c lv_font_gb2312_28.c
 *        -lpthread -lm (plus the host libcurl, since src/*.c now
 *        includes chat.c -- see test/run_asan.sh)
 * v2.7: 8 items ("AI 对话" before "返回首页", 45 deg spacing); the
 * initial top card is item 6 (base angle 270 deg, exactly on top).
 * v2.11: 9 items ("天气" at index 7, before "返回首页", 40 deg
 * spacing, initial rotation +30 deg so item 6 still sits exactly on
 * top: 6*40+30 = 270).
 * v2.12: 10 items ("益智游戏" at index 8, before "返回首页", 36 deg
 * spacing, initial rotation +54 deg so item 6 still sits exactly on
 * top: 6*36+54 = 270).
 * v2.17: 11 items ("音频设置" at index 9, before "返回首页", 360/11
 * deg spacing, initial rotation +74 deg so item 6 still sits on top:
 * 6*360/11+74 = 270.36).
 * Exit 0 = all checks pass. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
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
/* NOTE: LV_INDEV_DEF_READ_PERIOD is 30ms in this tree, so every stage
 * must advance lv time by >30ms or the indev read may never see it. */
static void press(int x, int y) { stage_pt.x = x; stage_pt.y = y; stage_state = LV_INDEV_STATE_PR; pump(8); }
static void move_to(int x, int y) { stage_pt.x = x; stage_pt.y = y; pump(8); }
static void release(void) { stage_state = LV_INDEV_STATE_REL; pump(8); }
/* drag along the ring from angle a0 to a1 (deg, LVGL convention), in steps */
static void drag_arc(int a0, int a1, int steps)
{
    double r0 = a0 * 3.14159265 / 180.0, r1 = a1 * 3.14159265 / 180.0;
    int x0 = 400 + (int)(175 * cos(r0)), y0 = 258 + (int)(175 * sin(r0));
    press(x0, y0);
    for (int s = 1; s <= steps; s++) {
        double t = (double)s / steps;
        double a = r0 + (r1 - r0) * t;
        move_to(400 + (int)(175 * cos(a)), 258 + (int)(175 * sin(a)));
    }
    release();
    pump(60);   /* let the 250ms snap animation finish */
}

static const char *t_names[11] = {
    "网络设置", "壁纸设置", "系统说明", "Nes游戏", "设备详情", "时间设置", "AI 对话", "天气", "益智游戏", "音频设置", "返回首页",
};

/* centre of card i, found by its label text (child order changes:
 * ring_layout() move_foreground()s the near-top cards) */
static void card_centre(int i, int *x, int *y)
{
    for (uint32_t k = 0; k < lv_obj_get_child_cnt(scr_menu); k++) {
        lv_obj_t *c = lv_obj_get_child(scr_menu, k);
        lv_area_t ar; lv_obj_get_coords(c, &ar);
        if (lv_area_get_width(&ar) != 100 || lv_area_get_height(&ar) != 52) continue;
        lv_obj_t *lb = lv_obj_get_child(c, 0);
        if (lb && strcmp(lv_label_get_text(lb), t_names[i]) == 0) {
            *x = (ar.x1 + ar.x2) / 2; *y = (ar.y1 + ar.y2) / 2;
            return;
        }
    }
    *x = -1; *y = -1;
}
/* index of the card nearest the top (smallest |y - 83| among card centres) */
static int top_card(void)
{
    int best = -1, best_d = 1 << 30;
    for (int i = 0; i < 11; i++) {
        int x, y; card_centre(i, &x, &y);
        int d = y - 83; if (d < 0) d = -d;
        if (d < best_d) { best_d = d; best = i; }
    }
    return best;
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

    /* build the real menu screen; build the 7 target screens so a tap
     * can actually switch to them (AI 对话 builds its own screen) */
    build_menu();
    build_net(); build_wp(); build_comms(); build_nes();
    build_dev(); build_clock(); build_time(); build_audio();
    lv_scr_load(scr_menu);
    pump(10);

    /* --- geometry: all 11 cards on the circle, radius 175 +- 2 --- */
    int on_circle = 1;
    for (int i = 0; i < 11; i++) {
        int x, y; card_centre(i, &x, &y);
        double d = sqrt((double)(x - 400) * (x - 400) + (double)(y - 258) * (y - 258));
        if (fabs(d - 175.0) > 3.0) { printf("  card %d at (%d,%d) dist=%.1f\n", i, x, y, d); on_circle = 0; }
    }
    CHECK(on_circle, "all 11 cards on the circle (dist from centre == 175 +-3px)");

    /* --- selection: item 6 ("AI 对话", base angle 6*360/11+74 = 270.36 deg)
     * sits on the top at the initial rotation. --- */
    int top = top_card();
    CHECK(top == 6, "initial top card is item 6 (angle 270 deg, exactly on top)");
    lv_obj_t *centre = NULL;
    for (uint32_t k = 0; k < lv_obj_get_child_cnt(scr_menu); k++) {
        lv_obj_t *c = lv_obj_get_child(scr_menu, k);
        lv_area_t ar; lv_obj_get_coords(c, &ar);
        if (lv_area_get_width(&ar) == 160 && lv_area_get_height(&ar) == 90) centre = c;
    }
    CHECK(centre != NULL, "centre disk (160x90) exists");
    lv_obj_t *name_lbl = centre ? lv_obj_get_child(centre, 0) : NULL;
    CHECK(name_lbl != NULL && strcmp(lv_label_get_text(name_lbl), "AI 对话") == 0,
          "centre label shows selected item name (AI 对话 = item 6)");

    /* --- drag: rotate the ring one item step counter-clockwise
     * (360/11 ~= 32.7 deg). Start on the top card (item 6, angle 270)
     * and drag to angle 237: item 7 (base 7*360/11+74 = 303.09) lands
     * at 270, exactly on top. --- */
    drag_arc(270, 237, 10);
    top = top_card();
    CHECK(top == 7, "after dragging 270->237 deg, top card is item 7 (snap)");
    int cx, cy; card_centre(7, &cx, &cy);
    CHECK(cy >= 75 && cy <= 91, "snapped item 7 sits at the top (y ~= 83)");
    name_lbl = centre ? lv_obj_get_child(centre, 0) : NULL;
    CHECK(name_lbl != NULL && strcmp(lv_label_get_text(name_lbl), "天气") == 0,
          "centre label follows the snap (天气 = item 7)");

    /* --- v2.6 item 2: every selection shows its full name in the centre
     * disk. The bug was a missing 说 glyph in FONT_MID (centre label
     * showed "系统明"); the text was always the full string, so this
     * drags each item to the top in turn and reads the label back. --- */
    for (int t = 0; t < 11; t++) {
        int cur = top_card();
        int delta = (cur - t) * 360 / 11;         /* deg to bring t to top */
        while (delta > 180) delta -= 360;
        while (delta <= -180) delta += 360;
        if (delta != 0) drag_arc(270, 270 + delta, 10);
        CHECK(top_card() == t, "snap brings the target item to the top");
        name_lbl = centre ? lv_obj_get_child(centre, 0) : NULL;
        char msg[96];
        snprintf(msg, sizeof(msg), "centre label shows full name '%s' (item %d)", t_names[t], t);
        CHECK(name_lbl != NULL && strcmp(lv_label_get_text(name_lbl), t_names[t]) == 0, msg);
    }

    /* --- tap on a card opens its screen: tap item 0 (网络设置).
     * Find its current centre and tap it without moving. --- */
    card_centre(0, &cx, &cy);
    press(cx, cy); release(); pump(10);
    CHECK(lv_scr_act() == scr_net, "tap on item 0 card opens 网络设置 screen");

    /* --- drag ending on a card must NOT open it: drag a long way and
     * release on top of a card. --- */
    lv_scr_load(scr_menu); pump(10);
    drag_arc(270, 200, 12);   /* rotate ~70 deg counter-clockwise */
    CHECK(lv_scr_act() == scr_menu, "drag ending on a card does NOT open a screen");
    top = top_card();
    int tx, ty; card_centre(top, &tx, &ty);
    CHECK(ty >= 75 && ty <= 91, "after drag, snapped card sits at the top");

    /* --- tap the centre disk opens the selected (top) item --- */
    lv_scr_load(scr_menu); pump(10);
    press(400, 258);
    CHECK(lv_obj_has_state(centre, LV_STATE_PRESSED), "centre disk is PRESSED on finger down");
    release(); pump(10);
    /* selected item after the last snap: whichever is on top now */
    lv_obj_t *act = lv_scr_act();
    CHECK(act != scr_menu, "tap on centre disk opens the selected item");

    /* --- v2.1 removals: no "菜单" title, no top-right screenshot
     * button, no live touch readout --- */
    lv_scr_load(scr_menu); pump(5);
    int found_title = 0, found_shot = 0, found_touch = 0;
    for (uint32_t k = 0; k < lv_obj_get_child_cnt(scr_menu); k++) {
        lv_obj_t *c = lv_obj_get_child(scr_menu, k);
        lv_area_t ar; lv_obj_get_coords(c, &ar);
        if (ar.x1 == 662 && ar.y1 == 6) found_shot = 1;
        if (lv_obj_check_type(c, &lv_label_class)) {
            const char *t = lv_label_get_text(c);
            if (t && strcmp(t, "菜单") == 0) found_title = 1;
            if (t && strncmp(t, "触摸 x=", 7) == 0) found_touch = 1;
        }
    }
    CHECK(!found_title, "v2.1: no '菜单' title label on the menu screen");
    CHECK(!found_shot, "v2.1: no screenshot button at top-right (662,6) -- moved to the toast");
    CHECK(!found_touch, "v2.1: no live touch readout label on the menu screen");

    printf(failures ? "RING TEST: %d FAILURES\n" : "RING TEST: all checks passed\n", failures);
    return failures ? 1 : 0;
}
