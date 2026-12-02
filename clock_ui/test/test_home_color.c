/* Host test for v2.9 -- home time/date colour (toast "时间颜色"
 * dropdown) + transparent scrim.
 * Real LVGL 8.3, no board, fake /data for ui.conf.
 *
 * Checks:
 *  - the scrim behind the home time/date is fully transparent
 *    (bg_opa 0 -- v2.1's dark scrim is gone; the object stays so its
 *    geometry + the hidden/reveal logic are unchanged)
 *  - default colour is 灰 (0x808080) with no ui.conf
 *  - ui.conf time_color=N loads (seeded 红=5 here) and colours both
 *    labels; the toast dropdown shows the same selection
 *  - selecting 蓝 (8) in the dropdown recolours both labels, persists
 *    time_color=8 to ui.conf, and survives a load round-trip
 *  - the colour applies in portrait too (orientation switch keeps it)
 *  - the colour dropdown sits at (528,28) 132x40 in landscape and
 *    (388,8) 80x40 in portrait (see toast_apply_layout)
 * Build: see test/run_asan.sh. Run from the tree root, under unshare
 * tmpfs /data (ui.conf is seeded there).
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

/* fake pointer indev (not used for taps here, but toast_init needs one) */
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

/* the toast panel: the child of lv_layer_top() that is 96px tall */
static lv_obj_t *toast_panel(void)
{
    lv_obj_t *layer = lv_layer_top();
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(layer); i++) {
        lv_obj_t *c = lv_obj_get_child(layer, i);
        lv_area_t a; lv_obj_get_coords(c, &a);
        if (lv_area_get_height(&a) == 96) return c;
    }
    return NULL;
}
/* the colour dropdown: its options contain 浅灰 (no other toast
 * dropdown does) */
static lv_obj_t *color_dd(void)
{
    lv_obj_t *p = toast_panel();
    if (!p) return NULL;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(p); i++) {
        lv_obj_t *c = lv_obj_get_child(p, i);
        if (!lv_obj_check_type(c, &lv_dropdown_class)) continue;
        const char *opts = lv_dropdown_get_options(c);
        if (opts && strstr(opts, "浅灰")) return c;
    }
    return NULL;
}
static lv_obj_t *orient_dd(void)
{
    lv_obj_t *p = toast_panel();
    if (!p) return NULL;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(p); i++) {
        lv_obj_t *c = lv_obj_get_child(p, i);
        if (!lv_obj_check_type(c, &lv_dropdown_class)) continue;
        const char *opts = lv_dropdown_get_options(c);
        if (opts && strstr(opts, "竖屏")) return c;
    }
    return NULL;
}
static void dd_select(lv_obj_t *dd, int idx)
{
    lv_dropdown_set_selected(dd, (uint16_t)idx);
    lv_event_send(dd, LV_EVENT_VALUE_CHANGED, NULL);
    pump(10);
}
static int label_color_is(lv_obj_t *label, uint32_t hex)
{
    lv_color_t c = lv_obj_get_style_text_color(label, 0);
    return c.full == lv_color_hex(hex).full;
}
static int conf_contains(const char *needle)
{
    FILE *f = fopen(UI_CONF_PATH, "r");
    char buf[512];
    size_t n;
    int found = 0;
    if (!f) return 0;
    n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';
    found = strstr(buf, needle) != NULL;
    return found;
}

int main(void)
{
    /* seed ui.conf BEFORE ui_config_load: red home time */
    mkdir("/data", 0777);
    mkdir("/data/wallpaper", 0777);
    FILE *cf = fopen(UI_CONF_PATH, "w");
    if (cf) { fputs("time_pos=1\nshot_hide=1\norient=0\ntime_color=5\n", cf); fclose(cf); }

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
    CHECK(g_time_color == 5, "ui.conf time_color=5 loads (红)");
    build_menu();
    build_time();
    toast_init();
    lv_scr_load(scr_time);
    pump(10);

    /* --- transparent scrim --- */
    CHECK(g_time_scrim != NULL, "home scrim object exists");
    CHECK(g_time_scrim && lv_obj_get_style_bg_opa(g_time_scrim, 0) == 0,
          "home scrim is fully transparent (bg_opa 0, v2.9)");
    {
        /* geometry unchanged (the object still drives the layout):
         * centred scrim is 460x180 at (170,140) */
        lv_area_t sa; lv_obj_get_coords(g_time_scrim, &sa);
        CHECK(sa.x1 == 170 && sa.y1 == 140 &&
              lv_area_get_width(&sa) == 460 && lv_area_get_height(&sa) == 180,
              "scrim geometry unchanged (460x180 at 170,140 centred)");
    }

    /* --- seeded colour applies to both labels --- */
    CHECK(label_color_is(g_time_label, 0xff0000), "time label is 红 (0xff0000) from seed");
    CHECK(label_color_is(g_date_label, 0xff0000), "date label is 红 (0xff0000) from seed");
    {
        lv_obj_t *dd = color_dd();
        CHECK(dd != NULL, "toast has a 时间颜色 dropdown");
        CHECK(dd && lv_dropdown_get_selected(dd) == 5, "colour dropdown selected=5 (红) from seed");
        lv_area_t a; lv_obj_get_coords(dd, &a);
        CHECK(a.x1 == 528 && a.y1 == 28 && lv_area_get_width(&a) == 132 && lv_area_get_height(&a) == 40,
              "colour dropdown at (528,28) 132x40 in landscape");
    }

    /* --- pick 蓝 in the dropdown: labels recolour + persist --- */
    dd_select(color_dd(), 8);
    CHECK(g_time_color == 8, "dropdown select sets g_time_color=8 (蓝)");
    CHECK(label_color_is(g_time_label, 0x0000ff), "time label is 蓝 (0x0000ff) after select");
    CHECK(label_color_is(g_date_label, 0x0000ff), "date label is 蓝 (0x0000ff) after select");
    CHECK(conf_contains("time_color=8"), "ui.conf persists time_color=8");

    /* --- load round-trip: fresh load keeps the colour --- */
    g_time_color = TIME_COLOR_GRAY;
    ui_config_load();
    CHECK(g_time_color == 8, "ui_config_load round-trips time_color=8");
    home_apply_time_color();
    CHECK(label_color_is(g_time_label, 0x0000ff), "time label still 蓝 after load round-trip");

    /* --- portrait keeps the colour (both orientations) --- */
    dd_select(orient_dd(), 1);
    CHECK(g_orient_portrait == 1, "orientation switched to portrait");
    CHECK(label_color_is(g_time_label, 0x0000ff), "time label still 蓝 in portrait");
    CHECK(label_color_is(g_date_label, 0x0000ff), "date label still 蓝 in portrait");
    {
        lv_obj_t *dd = color_dd();
        lv_area_t a; lv_obj_get_coords(dd, &a);
        CHECK(a.x1 == 388 && a.y1 == 8 && lv_area_get_width(&a) == 80 && lv_area_get_height(&a) == 40,
              "colour dropdown narrows to (388,8) 80x40 in portrait");
    }
    dd_select(orient_dd(), 0);
    CHECK(g_orient_portrait == 0, "orientation back to landscape");
    CHECK(label_color_is(g_time_label, 0x0000ff), "time label still 蓝 after returning to landscape");

    /* --- default (no time_color key): 灰 --- */
    cf = fopen(UI_CONF_PATH, "w");
    if (cf) { fputs("time_pos=1\nshot_hide=1\norient=0\n", cf); fclose(cf); }
    ui_config_load();
    CHECK(g_time_color == TIME_COLOR_GRAY, "no time_color key defaults to 灰 (2)");
    home_apply_time_color();
    CHECK(label_color_is(g_time_label, 0x808080), "time label is 灰 (0x808080) by default");
    CHECK(label_color_is(g_date_label, 0x808080), "date label is 灰 (0x808080) by default");

    printf(failures ? "HOME COLOR TEST: %d FAILURES\n" : "HOME COLOR TEST: all checks passed\n", failures);
    return failures ? 1 : 0;
}
