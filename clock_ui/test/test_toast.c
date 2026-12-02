/* Host test for v2.1 global toast (ui_toast.c) -- real LVGL 8.3 + fake
 * pointer indev. Checks, with no fbdev/evdev/board:
 *  - toast starts closed; swipe down from the top 24px strip opens it,
 *    swipe up on it closes it, tap outside closes it
 *  - a swipe starting BELOW the top strip does NOT open it
 *  - opening is blocked while another dropdown is open, and while the
 *    net keyboard is visible; unblocked once they close
 *  - the toast lives on lv_layer_top (present on every screen)
 *  - screenshot dropdown defaults to 隐藏Toast (hide=1); changing it
 *    to 保留Toast persists to /data/wallpaper/ui.conf, and a pre-seeded
 *    ui.conf is loaded (time_pos + shot_hide)
 *  - the position dropdown drives the home layout (all five options)
 *  - the live lines show 无网络 + the current date/time
 *  - v2.11: with cached weather data, the network line appends
 *    " · 福州 25°C 多云" (seeded /data/weather/cache.json)
 *  - the 截图 button restores the toast after the shot (hide mode)
 * Run under unshare with /data on tmpfs (see run_asan.sh) so the
 * ui.conf persistence checks can run; the test seeds ui.conf BEFORE
 * toast_init() and verifies the load.
 * Build: gcc -O1 -g -I. -Isrc test/test_toast.c $(ls src/*.c | grep -v main.c)
 *        $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c
 *        lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm
 * Exit 0 = all checks pass. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include "common.h"
#include "weather.h"
#include "ui_weather.h"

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
static void swipe(int x0, int y0, int x1, int y1)
{
    press(x0, y0);
    move_to((x0 + x1) / 2, (y0 + y1) / 2);
    move_to(x1, y1);
    release();
    pump(5);
}
static void tap(int x, int y) { press(x, y); release(); pump(5); }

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
/* the four dropdowns in the panel, identified by their OPTIONS
 * (v2.3 added the orientation dropdown, so child-list position no
 * longer identifies them -- the old first-two helper returned the
 * orientation dropdown as "position" and drove the screen into
 * portrait mid-test): shot-hide, position, orientation, colour
 * (v2.9) */
static void toast_dropdowns(lv_obj_t **shot_dd, lv_obj_t **pos_dd, lv_obj_t **orient_dd, lv_obj_t **color_dd)
{
    *shot_dd = *pos_dd = *orient_dd = *color_dd = NULL;
    lv_obj_t *p = toast_panel();
    if (!p) return;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(p); i++) {
        lv_obj_t *c = lv_obj_get_child(p, i);
        if (!lv_obj_check_type(c, &lv_dropdown_class)) continue;
        const char *opts = lv_dropdown_get_options(c);
        if (opts && strstr(opts, "隐藏Toast")) *shot_dd = c;
        else if (opts && strstr(opts, "右下")) *pos_dd = c;
        else if (opts && strstr(opts, "竖屏")) *orient_dd = c;
        else if (opts && strstr(opts, "浅灰")) *color_dd = c;
    }
}
/* find a label inside the panel whose text contains needle */
static const char *panel_label_with(const char *needle)
{
    lv_obj_t *p = toast_panel();
    if (!p) return NULL;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(p); i++) {
        lv_obj_t *c = lv_obj_get_child(p, i);
        if (!lv_obj_check_type(c, &lv_label_class)) continue;
        const char *t = lv_label_get_text(c);
        if (t && strstr(t, needle)) return t;
    }
    return NULL;
}
/* select a dropdown option through the production callback path
 * (set_selected + VALUE_CHANGED event, exactly what a real tap does
 * after LVGL resolves the row). pump(10) = 50ms of LVGL time: object
 * coordinates set by lv_obj_set_pos/size are only recalculated on the
 * display refresh cycle (30ms period), so a 25ms pump can leave stale
 * coords behind -- 50ms always covers a full refresh. */
static void dd_select(lv_obj_t *dd, int idx)
{
    lv_dropdown_set_selected(dd, (uint16_t)idx);
    lv_event_send(dd, LV_EVENT_VALUE_CHANGED, NULL);
    pump(10);
}

int main(void)
{
    /* seed ui.conf BEFORE toast_init() reads it */
    mkdir("/data", 0777);
    mkdir("/data/wallpaper", 0777);
    FILE *cf = fopen(UI_CONF_PATH, "w");
    if (cf) { fputs("time_pos=3\nshot_hide=0\n", cf); fclose(cf); }
    /* v2.11: seed a weather cache BEFORE ui_weather_build() (wx_init
     * loads it) so the toast network line can show cached weather.
     * Same shape as wx_cache_save() writes (see weather.c). */
    mkdir("/data/weather", 0777);
    cf = fopen("/data/weather/cache.json", "w");
    if (cf) {
        fputs("{\"city\":\"福州\",\"cond\":\"多云\",\"temp\":25,\"feels_like\":26,"
              "\"humidity\":50,\"wind_dir\":\"南风\",\"wind_scale\":\"2\",\"precip\":0.0,"
              "\"updated_at\":1796000000,\"hourly_temp\":[25,24,24,23,22,22,23,24,25,25,26,26,25,25,24,24,23,23,22,22,22,23,24,25],"
              "\"hourly_precip\":[0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0],"
              "\"hourly_fx\":[\"16:00\",\"17:00\",\"18:00\",\"19:00\",\"20:00\",\"21:00\",\"22:00\",\"23:00\",\"00:00\",\"01:00\",\"02:00\",\"03:00\",\"04:00\",\"05:00\",\"06:00\",\"07:00\",\"08:00\",\"09:00\",\"10:00\",\"11:00\",\"12:00\",\"13:00\",\"14:00\",\"15:00\"],"
              "\"daily_max\":[28,29,30,27,26,28,29],\"daily_min\":[18,19,20,18,17,19,20],"
              "\"daily_precip\":[0.0,0.0,0.5,1.0,0.0,0.0,0.2],"
              "\"daily_date\":[\"12-02\",\"12-03\",\"12-04\",\"12-05\",\"12-06\",\"12-07\",\"12-08\"]}\n", cf);
        fclose(cf);
    }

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

    /* load the seeded config BEFORE build_time(), like main.c does --
     * the home layout depends on g_time_pos */
    ui_config_load();

    build_boot(); build_conn(); build_time(); build_menu();
    build_net(); build_wp(); build_comms(); build_nes();
    build_dev(); build_clock();
    ui_weather_build();   /* v2.11: before toast_init, like main() */
    toast_init();
    lv_scr_load(scr_time);
    pump(10);

    /* --- seeded config loaded --- */
    CHECK(g_time_pos == 3, "seeded ui.conf: time_pos=3 loaded (右下)");
    CHECK(g_toast_shot_hide == 0, "seeded ui.conf: shot_hide=0 loaded (保留Toast)");
    lv_obj_t *shot_dd = NULL, *pos_dd = NULL, *orient_dd = NULL, *color_dd = NULL;
    toast_dropdowns(&shot_dd, &pos_dd, &orient_dd, &color_dd);
    CHECK(shot_dd != NULL && pos_dd != NULL && orient_dd != NULL && color_dd != NULL, "toast holds four dropdowns (shot-hide + position + orientation + colour)");
    CHECK(shot_dd && lv_dropdown_get_selected(shot_dd) == 1, "shot dropdown selected=1 (保留Toast) from seed");
    CHECK(pos_dd && lv_dropdown_get_selected(pos_dd) == 3, "position dropdown selected=3 (右下) from seed");
    CHECK(orient_dd && lv_dropdown_get_selected(orient_dd) == 0, "orientation dropdown selected=0 (横屏) from seed");
    CHECK(color_dd && lv_dropdown_get_selected(color_dd) == 2, "colour dropdown selected=2 (灰) from seed");
    lv_obj_t *panel = toast_panel();
    CHECK(panel != NULL, "toast panel exists on lv_layer_top()");
    CHECK(panel && lv_obj_get_parent(panel) == lv_layer_top(), "toast panel parent is lv_layer_top, not a screen");
    CHECK(!toast_is_open(), "toast starts closed");
    CHECK(panel && lv_obj_has_flag(panel, LV_OBJ_FLAG_HIDDEN), "toast panel starts hidden");

    /* --- show: swipe down from the top strip --- */
    swipe(400, 10, 400, 70);
    CHECK(toast_is_open(), "swipe down from top strip (400,10->70) opens the toast");
    CHECK(panel && !lv_obj_has_flag(panel, LV_OBJ_FLAG_HIDDEN), "toast panel visible after swipe down");

    /* --- live lines --- */
    toast_tick();
    CHECK(panel_label_with("无网络") != NULL, "network line shows 无网络 (host has no wifi)");
    /* v2.11: with cached weather data the network line appends the
     * weather segment (no-data case: test_weather.c nokey mode proves
     * wx_toast_suffix() is empty, so nothing is appended). */
    CHECK(panel_label_with("福州 25°C 多云") != NULL,
          "network line appends cached weather (无网络 · 福州 25°C 多云)");
    const char *dt = panel_label_with("年");
    CHECK(dt != NULL && strchr(dt, ':') != NULL, "date+time line shows a date and a time");

    /* --- hide: swipe up on the toast ---
     * v2.3: start at (650,50), NOT (400,50) -- (400,50) now lands on
     * the orientation dropdown (388..520, 28..68), and a swipe starting
     * on a clickable widget goes to the widget, not the toast. (650,50)
     * is on the panel (the network label there is not clickable).
     * v2.9: (650,50) is now on the colour dropdown (528..660, 28..68);
     * the toast dropdowns carry EVENT_BUBBLE (ui_toast.c), so the
     * swipe still reaches the panel handler and dismisses the toast,
     * and the release-guard closes the list the same press opens. */
    swipe(650, 50, 650, 5);
    CHECK(!toast_is_open(), "swipe up on the toast (650,50->5) hides it");
    /* v2.9 regression: the swipe started on the colour dropdown --
     * its list must NOT be left floating (the class handler opens it
     * on RELEASED even after a swipe away; the release-guard closes
     * it again). And a plain tap on the dropdown must still open it. */
    lv_obj_t *color_list = color_dd ? lv_dropdown_get_list(color_dd) : NULL;
    CHECK(!color_list || lv_obj_has_flag(color_list, LV_OBJ_FLAG_HIDDEN),
          "swipe-dismiss from the colour dropdown leaves its list closed");
    swipe(400, 10, 400, 70);
    CHECK(toast_is_open(), "toast re-opened for the colour-dropdown tap check");
    tap(594, 48);   /* centre of the colour dropdown (528..660, 28..68) */
    color_list = color_dd ? lv_dropdown_get_list(color_dd) : NULL;
    CHECK(color_list && !lv_obj_has_flag(color_list, LV_OBJ_FLAG_HIDDEN),
          "tap on the colour dropdown still opens its list");
    tap(400, 300);  /* dismiss (tap outside) */
    CHECK(!toast_is_open(), "toast dismissed after the colour-dropdown tap check");

    /* v2.9 regression: a swipe up starting on the 截图 button must
     * dismiss the toast WITHOUT taking a screenshot -- the CLICKED
     * the sticky act object still delivers is consumed by
     * toast_shot_cb via g_toast_swipe_dismissed. */
    {
        int shots_before = 0;
        DIR *d = opendir("/data/screenshots");
        if (d) { struct dirent *de; while ((de = readdir(d))) if (de->d_name[0] != '.') shots_before++; closedir(d); }
        swipe(400, 10, 400, 70);
        CHECK(toast_is_open(), "toast re-opened for the screenshot-button swipe check");
        swipe(194, 48, 194, 3);   /* centre of the 截图 button (152..236, 28..68) */
        CHECK(!toast_is_open(), "swipe up from the 截图 button hides the toast");
        int shots_after = 0;
        d = opendir("/data/screenshots");
        if (d) { struct dirent *de; while ((de = readdir(d))) if (de->d_name[0] != '.') shots_after++; closedir(d); }
        CHECK(shots_after == shots_before, "swipe up from the 截图 button takes no screenshot");
    }

    /* --- hide: tap outside --- */
    swipe(400, 10, 400, 70);
    CHECK(toast_is_open(), "toast re-opened for the tap-outside check");
    tap(400, 300);
    CHECK(!toast_is_open(), "tap outside the toast (400,300) hides it");

    /* --- swipe starting BELOW the top strip does NOT open --- */
    swipe(400, 100, 400, 200);
    CHECK(!toast_is_open(), "swipe starting at y=100 (below the top strip) does NOT open the toast");

    /* --- blocked while another dropdown is open --- */
    lv_scr_load(scr_wp); pump(5);
    lv_obj_t *src_dd = NULL;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(scr_wp); i++) {
        lv_obj_t *c = lv_obj_get_child(scr_wp, i);
        if (lv_obj_check_type(c, &lv_dropdown_class)) { src_dd = c; break; }
    }
    CHECK(src_dd != NULL, "wallpaper source dropdown found");
    tap(210, 86);   /* open the source dropdown */
    lv_obj_t *src_list = lv_dropdown_get_list(src_dd);
    CHECK(src_list && !lv_obj_has_flag(src_list, LV_OBJ_FLAG_HIDDEN), "source dropdown list is open");
    swipe(400, 10, 400, 70);
    CHECK(!toast_is_open(), "top-strip swipe does NOT open the toast while a dropdown is open");
    /* LVGL defocus-closes the dropdown on the swipe's press (the press
     * targets the screen, so the dropdown gets LV_EVENT_DEFOCUSED and
     * closes) -- so after the blocked swipe the list is closed again
     * and the next swipe is allowed. */
    CHECK(!src_list || lv_obj_has_flag(src_list, LV_OBJ_FLAG_HIDDEN), "the blocked swipe defocus-closed the dropdown list");
    swipe(400, 10, 400, 70);
    CHECK(toast_is_open(), "top-strip swipe opens the toast once the dropdown is closed");
    tap(400, 300);  /* dismiss */
    CHECK(!toast_is_open(), "toast dismissed after the dropdown-block check");

    /* --- blocked while the net keyboard is visible --- */
    lv_scr_load(scr_net); pump(5);
    CHECK(g_pass_kb != NULL, "net keyboard object exists");
    lv_obj_clear_flag(g_pass_kb, LV_OBJ_FLAG_HIDDEN);   /* simulate typing */
    pump(5);
    swipe(400, 10, 400, 70);
    CHECK(!toast_is_open(), "top-strip swipe does NOT open the toast while the keyboard is visible");
    lv_obj_add_flag(g_pass_kb, LV_OBJ_FLAG_HIDDEN);
    pump(5);
    swipe(400, 10, 400, 70);
    CHECK(toast_is_open(), "top-strip swipe opens the toast once the keyboard is hidden");
    tap(750, 200);   /* empty area on scr_net (the list spans x 100..700) */
    CHECK(!toast_is_open(), "toast dismissed after the keyboard-block check");

    /* --- screenshot dropdown: real tap selects 保留Toast -> 隐藏Toast --- */
    lv_scr_load(scr_time); pump(5);
    swipe(400, 10, 400, 70);
    CHECK(toast_is_open(), "toast open for the dropdown checks");
    /* open the shot dropdown with a real tap, then tap option 1
     * (保留Toast is currently selected, so tap option 0 = 隐藏Toast):
     * the list opens below the button; rows are list_h/2 each. */
    tap(78, 48);
    lv_obj_t *shot_list = lv_dropdown_get_list(shot_dd);
    CHECK(shot_list && !lv_obj_has_flag(shot_list, LV_OBJ_FLAG_HIDDEN), "shot dropdown list opens on tap");
    pump(10);   /* let the refresh cycle place the list before reading its coords */
    lv_area_t la; lv_obj_get_coords(shot_list, &la);
    int row_h = lv_area_get_height(&la) / 2;
    tap(78, la.y1 + row_h / 2);   /* option 0 = 隐藏Toast */
    CHECK(g_toast_shot_hide == 1, "tap selects 隐藏Toast -> g_toast_shot_hide=1");
    CHECK(lv_dropdown_get_selected(shot_dd) == 0, "shot dropdown selected=0 after the tap");
    /* persistence: ui.conf now says shot_hide=1 */
    cf = fopen(UI_CONF_PATH, "r");
    char conf[256] = "";
    if (cf) { size_t n = fread(conf, 1, sizeof(conf) - 1, cf); conf[n] = 0; fclose(cf); }
    CHECK(strstr(conf, "shot_hide=1") != NULL, "ui.conf persisted shot_hide=1 after the tap");

    /* --- position dropdown drives the home layout (all five) --- */
    struct { int sel; int sx, sy, sw, sh; int hidden; } pos_cases[] = {
        { 1, 170, 140, 460, 180, 0 },   /* 居中 */
        { 2, 12, 372, 420, 96, 0 },    /* 左下 */
        { 3, 368, 372, 420, 96, 0 },   /* 右下 */
        { 4, 0, 0, 800, 40, 0 },       /* 顶部 */
        { 0, 0, 0, 0, 0, 1 },          /* 不显示 */
    };
    for (size_t k = 0; k < sizeof(pos_cases) / sizeof(pos_cases[0]); k++) {
        dd_select(pos_dd, pos_cases[k].sel);
        CHECK(g_time_pos == pos_cases[k].sel, "position dropdown sets g_time_pos");
        if (pos_cases[k].hidden) {
            CHECK(lv_obj_has_flag(g_time_scrim, LV_OBJ_FLAG_HIDDEN), "position 不显示 hides the scrim");
            CHECK(lv_obj_has_flag(g_time_label, LV_OBJ_FLAG_HIDDEN), "position 不显示 hides the time label");
        } else {
            lv_area_t sa; lv_obj_get_coords(g_time_scrim, &sa);
            char msg[128];
            snprintf(msg, sizeof(msg), "position %d: scrim at (%d,%d) %dx%d",
                     pos_cases[k].sel, pos_cases[k].sx, pos_cases[k].sy,
                     pos_cases[k].sw, pos_cases[k].sh);
            CHECK(sa.x1 == pos_cases[k].sx && sa.y1 == pos_cases[k].sy &&
                  lv_area_get_width(&sa) == pos_cases[k].sw &&
                  lv_area_get_height(&sa) == pos_cases[k].sh, msg);
            CHECK(!lv_obj_has_flag(g_time_scrim, LV_OBJ_FLAG_HIDDEN), "position != hidden: scrim visible");
        }
    }
    /* persistence of the last position (0 = 不显示) */
    cf = fopen(UI_CONF_PATH, "r");
    conf[0] = 0;
    if (cf) { size_t n = fread(conf, 1, sizeof(conf) - 1, cf); conf[n] = 0; fclose(cf); }
    CHECK(strstr(conf, "time_pos=0") != NULL, "ui.conf persisted time_pos=0");
    /* restore centre for the remaining checks */
    dd_select(pos_dd, 1);

    /* --- 截图 button restores the toast after the shot (hide mode) --- */
    CHECK(g_toast_shot_hide == 1, "hide mode on for the screenshot-button check");
    CHECK(toast_is_open(), "toast open before tapping 截图");
    tap(194, 48);   /* the 截图 button in the toast */
    CHECK(toast_is_open(), "toast is open again after the screenshot (restored)");
    /* keep mode: 保留Toast also leaves it open */
    dd_select(shot_dd, 1);
    CHECK(g_toast_shot_hide == 0, "keep mode on for the second screenshot check");
    tap(194, 48);
    CHECK(toast_is_open(), "toast stays open after the screenshot in keep mode");

    printf(failures ? "TOAST TEST: %d FAILURES\n" : "TOAST TEST: all checks passed\n", failures);
    return failures ? 1 : 0;
}
