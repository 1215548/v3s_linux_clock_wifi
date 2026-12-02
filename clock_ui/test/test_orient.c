/* Host test for v2.3 -- landscape/portrait home screen.
 *
 * What this proves on the host (real LVGL 8.3 + real app code, fake
 * /data under unshare tmpfs, fake indev delivering PHYSICAL points):
 *   1. rotation switch sequence: show(scr_time) in landscape ->
 *      ROT_NONE 800x480; ui_apply_orientation(1) -> ROT_90 480x800
 *      with the portrait home layout; show(scr_menu) -> ROT_NONE;
 *      back home -> ROT_90 again.
 *   2. touch round-trip through the REAL LVGL indev path: a fake
 *      indev delivers physical landscape points, LVGL's
 *      indev_pointer_proc rotates them (ROT_90: logical =
 *      (479-py, px)), and touch_phys_to_logical() returns the same
 *      point. The display mapping (logical -> physical: (ly, 479-lx))
 *      composed with the input mapping is the identity, so the two
 *      maps are exact inverses -- this is the proof that the app must
 *      NOT remap points in touch_read_cb (double rotation).
 *   3. portrait wallpaper load/decode: load_truecolor_wh descriptor,
 *      jpg_to_truecolor_wh at 480x800, wp_set_current(_v) while
 *      portrait (home bg reloaded) vs landscape (CURRENT written but
 *      home bg untouched).
 *   4. toast portrait layout: panel 480 wide, all children inside,
 *      3 dropdowns incl. the orient one, hint hidden in portrait.
 *   5. preview rotation: _v source -> tall 114x190 descriptor at
 *      (543,224); _h source -> wide 317x190 at (441,224).
 *   6. set-guard: _v preview on a landscape screen is refused with
 *      the "请先把屏幕切到竖屏" prompt and CURRENT is untouched;
 *      the same file on a portrait screen applies.
 *   7. filename letters: wp_orient_of_path battery, F-name letters
 *      via wp_store_save_to_local, screenshot_name_for.
 *   8. ui.conf orient persistence (load + atomic save).
 *   9. upload adopt per orientation: both stagings adopted in one
 *      tick into their own CURRENT files.
 *  10. warm-both helpers (URL/path only -- no network on the host).
 *  11. portrait right-edge menu gesture (logical x>=440) through the
 *      real gesture path, plus the landscape control (x=470 < 760
 *      does NOT open the menu), and the toast swipe-down in portrait.
 *
 * The board still has to prove: which physical edge is up (left
 * edge, ROT_90), the touch mapping against the serial log, the
 * portrait download on switch, and the preset fallback.
 * Build: gcc -O1 -g -I. -Isrc test/test_orient.c [all src .c except
 *        main.c] [all lvgl .c] lv_drivers/indev/evdev.c
 *        lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm
 * Exit 0 = all checks pass. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include "common.h"
#include "wallpaper.h"
#include "screenshot.h"
#include "touch_cal.h"

/* wp_apply_btn_cb has no header (defined in ui_wp.c only) */
void wp_apply_btn_cb(lv_event_t *e);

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
/* press/move/release in PHYSICAL coordinates (what the hardware
 * reports); LVGL rotates them into logical coordinates. */
static void press_phys(int x, int y) { stage_pt.x = x; stage_pt.y = y; stage_state = LV_INDEV_STATE_PR; pump(8); }
static void move_phys(int x, int y) { stage_pt.x = x; stage_pt.y = y; pump(8); }
static void release_phys(void) { stage_state = LV_INDEV_STATE_REL; pump(8); }
/* portrait only: logical (lx,ly) -> physical (ly, 479-lx) -- the
 * inverse of the input transform, used to drive gestures in logical
 * terms through the fake (physical) indev. */
static void press_log(int lx, int ly) { press_phys(ly, 479 - lx); }
static void move_log(int lx, int ly) { move_phys(ly, 479 - lx); }

/* write a WALLPAPER_SIZE file filled with one byte; set its mtime */
static void seed_file(const char *path, unsigned char fill, struct timespec mt)
{
    static unsigned char blk[65536];
    memset(blk, fill, sizeof blk);
    FILE *f = fopen(path, "wb");
    if (!f) { printf("FAIL: cannot create %s\n", path); failures++; return; }
    size_t left = WALLPAPER_SIZE;
    while (left > 0) {
        size_t n = left > sizeof blk ? sizeof blk : left;
        if (fwrite(blk, 1, n, f) != n) break;
        left -= n;
    }
    fclose(f);
    struct timespec ts[2] = { mt, mt };
    if (utimensat(AT_FDCWD, path, ts, 0) != 0) { printf("FAIL: utimensat %s\n", path); failures++; }
}
static unsigned char file_first_byte(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    int c = fgetc(f);
    fclose(f);
    return (unsigned char)c;
}
static void file_first4(const char *path, unsigned char out[4])
{
    FILE *f = fopen(path, "rb");
    if (!f) { memset(out, 0, 4); return; }
    if (fread(out, 1, 4, f) != 4) memset(out, 0, 4);
    fclose(f);
}
/* the toast panel: the child of lv_layer_top() that is 96px tall */
static lv_obj_t *toast_panel(void)
{
    lv_obj_t *layer = lv_layer_top();
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(layer); i++) {
        lv_obj_t *c = lv_obj_get_child(layer, i);
        if (lv_obj_get_height(c) == 96) return c;
    }
    return NULL;
}
/* all dropdowns that are direct children of the toast panel, in
 * creation order (shot-hide, position, orientation) */
static int toast_dropdowns(lv_obj_t **out, int maxn)
{
    lv_obj_t *p = toast_panel();
    if (!p) return 0;
    int n = 0;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(p) && n < maxn; i++) {
        lv_obj_t *c = lv_obj_get_child(p, i);
        if (lv_obj_check_type(c, &lv_dropdown_class)) out[n++] = c;
    }
    return n;
}
/* the logical point LVGL currently reports for the fake indev */
static void indev_logical(lv_point_t *pt)
{
    lv_indev_t *in = lv_indev_get_next(NULL);
    lv_indev_get_point(in, pt);
}

int main(void)
{
    mkdir("/data", 0777);
    mkdir("/data/wallpaper", 0777);
    mkdir("/data/wallpaper/net", 0777);
    /* seed ui.conf landscape first -- the boot orientation */
    FILE *cf = fopen(UI_CONF_PATH, "w");
    if (cf) { fputs("time_pos=1\nshot_hide=1\norient=0\n", cf); fclose(cf); }

    /* seed the CURRENT files BEFORE build_time() -- it loads the home
     * background at build time, and a later seed would leave the solid
     * fill in place until the next reload. */
    struct timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    struct timespec t0 = { now.tv_sec - 7200, 0 };
    struct timespec t_new = { now.tv_sec - 3600, 0 };
    seed_file(WALLPAPER_CURRENT, 0x11, t0);
    seed_file(WALLPAPER_CURRENT_V, 0x55, t0);

    lv_init();
    static lv_disp_draw_buf_t draw_buf;
    lv_disp_draw_buf_init(&draw_buf, buf1, NULL, 800 * 100);
    static lv_disp_drv_t disp_drv;
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = 800; disp_drv.ver_res = 480;
    disp_drv.flush_cb = dummy_flush; disp_drv.draw_buf = &draw_buf;
    disp_drv.sw_rotate = 1;   /* like main.c: without it draw_buf_rotate never runs */
    lv_disp_drv_register(&disp_drv);
    static lv_indev_drv_t indev_drv;
    lv_indev_drv_init(&indev_drv);
    indev_drv.type = LV_INDEV_TYPE_POINTER;
    indev_drv.read_cb = fake_read;
    lv_indev_drv_register(&indev_drv);

    ui_config_load();
    CHECK(g_orient_portrait == 0, "seeded ui.conf: orient=0 loads as landscape");

    build_boot(); build_conn(); build_time(); build_menu();
    build_net(); build_wp(); build_comms(); build_nes();
    build_dev(); build_clock();
    toast_init();

    lv_disp_t *disp = lv_disp_get_default();

    /* ---- 1. rotation switch sequence ---- */
    show(scr_time);
    pump(10);
    CHECK(lv_disp_get_rotation(disp) == LV_DISP_ROT_NONE, "landscape home: rotation NONE");
    CHECK(lv_disp_get_hor_res(disp) == 800 && lv_disp_get_ver_res(disp) == 480,
          "landscape home: logical size 800x480");
    CHECK(lv_obj_get_width(scr_time) == 800 && lv_obj_get_height(scr_time) == 480,
          "landscape home: scr_time is 800x480");
    CHECK(g_wp_dsc.header.w == 800 && g_wp_dsc.header.h == 480 && g_wp_px[0] == 0x11,
          "landscape home: bg is the 800x480 CURRENT (0x11)");

    ui_apply_orientation(1);
    pump(10);
    CHECK(lv_disp_get_rotation(disp) == LV_DISP_ROT_90, "portrait home: rotation is ROT_90 (not ROT_270)");
    CHECK(lv_disp_get_hor_res(disp) == 480 && lv_disp_get_ver_res(disp) == 800,
          "portrait home: logical size 480x800");
    CHECK(lv_obj_get_width(scr_time) == 480 && lv_obj_get_height(scr_time) == 800,
          "portrait home: scr_time is 480x800");
    CHECK(g_wp_dsc.header.w == 480 && g_wp_dsc.header.h == 800 && g_wp_px[0] == 0x55,
          "portrait home: bg is the 480x800 CURRENT_V (0x55)");
    /* portrait CENTER scrim: (30,310,420,180) -- find the 420x180 child */
    int found_scrim = 0;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(scr_time); i++) {
        lv_obj_t *c = lv_obj_get_child(scr_time, i);
        if (lv_obj_get_width(c) == 420 && lv_obj_get_height(c) == 180 &&
            lv_obj_get_x(c) == 30 && lv_obj_get_y(c) == 310) found_scrim = 1;
    }
    CHECK(found_scrim, "portrait home: CENTER scrim at (30,310,420,180)");

    show(scr_menu);
    pump(10);
    CHECK(lv_disp_get_rotation(disp) == LV_DISP_ROT_NONE, "menu: rotation back to NONE");
    CHECK(lv_disp_get_hor_res(disp) == 800 && lv_obj_get_width(scr_menu) == 800,
          "menu: logical size back to 800x480");
    show(scr_time);
    pump(10);
    CHECK(lv_disp_get_rotation(disp) == LV_DISP_ROT_90, "back home: rotation ROT_90 again");
    CHECK(lv_scr_act() == scr_time, "back home: scr_time is active");

    /* ---- 2. touch round-trip through the real LVGL indev ---- */
    static const lv_point_t phys_pts[] = {{100, 200}, {0, 0}, {799, 479}, {400, 240}, {799, 0}};
    for (size_t k = 0; k < sizeof(phys_pts) / sizeof(phys_pts[0]); k++) {
        lv_point_t p = phys_pts[k];
        press_phys(p.x, p.y);
        lv_point_t log;
        indev_logical(&log);
        int hx, hy;
        touch_phys_to_logical(p.x, p.y, &hx, &hy);
        lv_point_t helper = { hx, hy };
        char b[160];
        snprintf(b, sizeof(b), "portrait indev: phys (%d,%d) -> logical (%d,%d)",
                 (int)p.x, (int)p.y, (int)log.x, (int)log.y);
        CHECK(log.x == 479 - p.y && log.y == p.x, b);
        snprintf(b, sizeof(b), "helper matches LVGL for phys (%d,%d)", (int)p.x, (int)p.y);
        CHECK(helper.x == log.x && helper.y == log.y, b);
        /* display map (logical -> physical) composed with the input
         * map is the identity: physical back out of the logical point */
        lv_point_t back = { log.y, 479 - log.x };
        snprintf(b, sizeof(b), "display ∘ input is identity for phys (%d,%d)", (int)p.x, (int)p.y);
        CHECK(back.x == p.x && back.y == p.y, b);
        release_phys();
    }
    /* landscape: identity */
    ui_apply_orientation(0);
    pump(10);
    press_phys(100, 200);
    lv_point_t log;
    indev_logical(&log);
    CHECK(log.x == 100 && log.y == 200, "landscape indev: phys (100,200) -> logical (100,200), no rotation");
    release_phys();
    ui_apply_orientation(1);
    pump(10);

    /* ---- 3. portrait wallpaper load/decode ---- */
    int rc = jpg_to_truecolor_wh("/data/wallpaper/gen_v.jpg", "/tmp/jpg_v.truecolor", 480, 800);
    CHECK(rc == 1, "jpg_to_truecolor_wh: 480x800 portrait JPEG decodes");
    struct stat st;
    CHECK(stat("/tmp/jpg_v.truecolor", &st) == 0 && st.st_size == WALLPAPER_SIZE,
          "jpg_to_truecolor_wh: portrait output is 1,536,000 bytes");
    unsigned char px[4];
    file_first4("/tmp/jpg_v.truecolor", px);
    /* gen_v.jpg is a solid RGB (20,200,90) -> BGRA (90,200,20,255), ±2 for JPEG */
    CHECK(abs((int)px[0] - 90) <= 2 && abs((int)px[1] - 200) <= 2 &&
          abs((int)px[2] - 20) <= 2 && px[3] == 0xff,
          "jpg_to_truecolor_wh: first pixel is the seeded solid colour (90,200,20,255)");
    rc = jpg_to_truecolor_wh("/data/wallpaper/gen_h.jpg", "/tmp/jpg_h.truecolor", 800, 480);
    CHECK(rc == 1, "jpg_to_truecolor_wh: 800x480 landscape JPEG decodes");
    /* wp_set_current(_v) while portrait: CURRENT written AND home bg reloaded */
    rc = wp_set_current("/data/wallpaper/gen_v.jpg");
    file_first4(WALLPAPER_CURRENT_V, px);
    CHECK(rc == 1 && abs((int)px[0] - 90) <= 2,
          "portrait wp_set_current(_v jpg): CURRENT_V written from the JPEG");
    CHECK(g_wp_dsc.header.w == 480 && g_wp_dsc.header.h == 800 && abs((int)g_wp_px[0] - 90) <= 2,
          "portrait wp_set_current(_v jpg): home bg reloaded to the new image");
    /* wp_set_current(_v) while landscape: CURRENT written, home bg untouched */
    ui_apply_orientation(0);
    pump(10);
    CHECK(g_wp_dsc.header.w == 800 && g_wp_px[0] == 0x11, "landscape home: bg back to CURRENT (0x11)");
    rc = wp_set_current("/data/wallpaper/gen_v.jpg");
    file_first4(WALLPAPER_CURRENT_V, px);
    CHECK(rc == 1 && abs((int)px[0] - 90) <= 2,
          "landscape wp_set_current(_v jpg): CURRENT_V still written");
    CHECK(g_wp_dsc.header.w == 800 && g_wp_dsc.header.h == 480 && g_wp_px[0] == 0x11,
          "landscape wp_set_current(_v jpg): home bg NOT reloaded (still 0x11)");
    ui_apply_orientation(1);
    pump(10);

    /* ---- 4. toast portrait layout ---- */
    lv_obj_t *panel = toast_panel();
    CHECK(panel != NULL, "toast panel exists in portrait");
    CHECK(panel && lv_obj_get_width(panel) == 480 && lv_obj_get_height(panel) == 96,
          "portrait toast: panel is 480x96 (no 800px overflow)");
    int inside = 1;
    if (panel) {
        for (uint32_t i = 0; i < lv_obj_get_child_cnt(panel); i++) {
            lv_obj_t *c = lv_obj_get_child(panel, i);
            if (lv_obj_get_x(c) < 0 || lv_obj_get_y(c) < 0 ||
                lv_obj_get_x(c) + lv_obj_get_width(c) > 480 ||
                lv_obj_get_y(c) + lv_obj_get_height(c) > 96) inside = 0;
        }
    }
    CHECK(inside, "portrait toast: every child fits inside the 480x96 panel");
    lv_obj_t *dds[4];
    int ndd = toast_dropdowns(dds, 4);
    CHECK(ndd == 4, "portrait toast: four dropdowns (shot-hide, position, orientation, colour)");
    int orient_dd = -1;
    for (int i = 0; i < ndd; i++) {
        const char *opts = lv_dropdown_get_options(dds[i]);
        if (opts && strstr(opts, "竖屏")) orient_dd = i;
    }
    CHECK(orient_dd >= 0, "portrait toast: one dropdown offers 横屏/竖屏");
    /* the orient dropdown selection is synced by the config watcher
     * (one poll tick after ui_apply_orientation saved ui.conf), not
     * by ui_apply_orientation itself -- run it before asserting. */
    ui_config_watch_tick();
    CHECK(orient_dd >= 0 && lv_dropdown_get_selected(dds[orient_dd]) == 1,
          "portrait toast: orient dropdown selected=1 (竖屏)");
    /* hint is hidden in portrait (no room on the second row) */
    int hint_hidden = 1;
    if (panel) {
        for (uint32_t i = 0; i < lv_obj_get_child_cnt(panel); i++) {
            lv_obj_t *c = lv_obj_get_child(panel, i);
            if (!lv_obj_check_type(c, &lv_label_class)) continue;
            const char *t = lv_label_get_text(c);
            if (t && strstr(t, "左滑") && !lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN)) hint_hidden = 0;
        }
    }
    CHECK(hint_hidden, "portrait toast: hint label is hidden");
    ui_apply_orientation(0);
    pump(10);
    panel = toast_panel();
    CHECK(panel && lv_obj_get_width(panel) == 800, "landscape toast: panel back to 800 wide");
    ui_apply_orientation(1);
    pump(10);

    /* ---- 5. preview rotation ---- */
    seed_file("/data/wallpaper/local_v.truecolor", 0x66, t0);
    seed_file("/data/wallpaper/local_h.truecolor", 0x77, t0);
    lv_scr_load(scr_wp);
    pump(10);
    rc = wp_preview_show("/data/wallpaper/local_v.truecolor");
    pump(10);   /* coords from lv_obj_set_size/align land on the refresh cycle */
    CHECK(rc == 1, "preview _v truecolor: wp_preview_show succeeds");
    CHECK(g_wp_preview_dsc.header.w == 114 && g_wp_preview_dsc.header.h == 190,
          "preview _v: tall descriptor 114x190");
    CHECK(lv_obj_get_x(g_wp_preview) == 543 && lv_obj_get_y(g_wp_preview) == 224,
          "preview _v: img centred in the tall box at (543,224)");
    rc = wp_preview_show("/data/wallpaper/local_h.truecolor");
    pump(10);
    CHECK(rc == 1, "preview _h truecolor: wp_preview_show succeeds");
    CHECK(g_wp_preview_dsc.header.w == 317 && g_wp_preview_dsc.header.h == 190,
          "preview _h: wide descriptor 317x190");
    CHECK(lv_obj_get_x(g_wp_preview) == 441 && lv_obj_get_y(g_wp_preview) == 224,
          "preview _h: img centred in the wide box at (441,224)");

    /* ---- 6. set-guard ---- */
    CHECK(wp_can_apply("/data/wallpaper/local_v.truecolor") == 1, "guard: _v applies while portrait");
    CHECK(wp_can_apply("/data/wallpaper/local_h.truecolor") == 0, "guard: _h refused while portrait");
    CHECK(wp_can_apply("/data/wallpaper/current.truecolor") == 0, "guard: letter-less file counts as landscape, refused while portrait");
    ui_apply_orientation(0);
    pump(10);
    CHECK(wp_can_apply("/data/wallpaper/local_h.truecolor") == 1, "guard: _h applies while landscape");
    CHECK(wp_can_apply("/data/wallpaper/local_v.truecolor") == 0, "guard: _v refused while landscape");
    CHECK(wp_can_apply("/data/wallpaper/current.truecolor") == 1, "guard: letter-less file applies while landscape");
    /* refused apply: preview _v on landscape, tap 设为壁纸.
     * NOTE: the file MUST end in "_v" -- "local_v2" would not count
     * (the letter is the last char of the stem). */
    seed_file("/data/wallpaper/local2_v.truecolor", 0x99, t0);
    wp_preview_show("/data/wallpaper/local2_v.truecolor");
    unsigned char before = file_first_byte(WALLPAPER_CURRENT_V);
    wp_apply_btn_cb(NULL);
    CHECK(strstr(lv_label_get_text(g_wp_status), "请先把屏幕切到竖屏") != NULL,
          "guard: _v on landscape shows the switch-first prompt");
    CHECK(file_first_byte(WALLPAPER_CURRENT_V) == before,
          "guard: refused apply leaves CURRENT_V untouched");
    /* matching apply: same file on portrait */
    ui_apply_orientation(1);
    pump(10);
    wp_preview_show("/data/wallpaper/local2_v.truecolor");
    wp_apply_btn_cb(NULL);
    CHECK(strstr(lv_label_get_text(g_wp_status), "已设为壁纸") != NULL,
          "guard: _v on portrait applies (status says 已设为壁纸)");
    CHECK(file_first_byte(WALLPAPER_CURRENT_V) == 0x99,
          "guard: matching apply writes CURRENT_V (0x99)");

    /* ---- 7. filename letters ---- */
    CHECK(wp_orient_of_path("current_h.truecolor") == 0, "letters: current_h -> 0");
    CHECK(wp_orient_of_path("current_v.truecolor") == 1, "letters: current_v -> 1");
    CHECK(wp_orient_of_path("/data/wallpaper/net/current_v.jpg") == 1, "letters: net/current_v.jpg -> 1");
    CHECK(wp_orient_of_path("saved_20261201_120000_h.jpg") == 0, "letters: saved_..._h.jpg -> 0");
    CHECK(wp_orient_of_path("screenshot_20261201_120000_v.bmp") == 1, "letters: screenshot_..._v.bmp -> 1");
    CHECK(wp_orient_of_path("current.truecolor") == -1, "letters: current.truecolor -> -1 (no letter)");
    CHECK(wp_orient_of_path("wallpaper.truecolor") == -1, "letters: wallpaper.truecolor -> -1 (no letter)");
    CHECK(wp_orient_of_path("upload_20261201_120000_v.truecolor") == 1, "letters: upload_..._v.truecolor -> 1");
    CHECK(wp_orient_of_path("preview_snapshot_H.jpg") == 0, "letters: uppercase _H -> 0");
    CHECK(wp_orient_of_path(NULL) == -1, "letters: NULL -> -1");
    char nm[256];
    screenshot_name_for("20261201_120000", 0, ".bmp", nm, sizeof(nm));
    CHECK(strcmp(nm, "/data/screenshots/screenshot_20261201_120000_h.bmp") == 0,
          "letters: screenshot name landscape gains _h");
    screenshot_name_for("20261201_120000", 1, ".ppm", nm, sizeof(nm));
    CHECK(strcmp(nm, "/data/screenshots/screenshot_20261201_120000_v.ppm") == 0,
          "letters: screenshot name portrait gains _v");
    char dst[256];
    int ev = 0;
    rc = wp_store_save_to_local("/data/wallpaper/gen_v.jpg", dst, sizeof(dst), &ev);
    CHECK(rc == 1 && strstr(dst, "_v.jpg") != NULL,
          "letters: F save of a _v source is named saved_..._v.jpg");
    rc = wp_store_save_to_local("/data/wallpaper/gen_h.jpg", dst, sizeof(dst), &ev);
    CHECK(rc == 1 && strstr(dst, "_h.jpg") != NULL,
          "letters: F save of a _h source is named saved_..._h.jpg");

    /* ---- 8. ui.conf orient persistence ---- */
    cf = fopen(UI_CONF_PATH, "w");
    if (cf) { fputs("time_pos=2\nshot_hide=0\norient=1\n", cf); fclose(cf); }
    ui_config_load();
    CHECK(g_orient_portrait == 1 && g_time_pos == 2 && g_toast_shot_hide == 0,
          "ui.conf: orient=1 + time_pos=2 + shot_hide=0 load together");
    g_orient_portrait = 0;
    ui_config_save();
    char conf[512] = "";
    FILE *rf = fopen(UI_CONF_PATH, "r");
    if (rf) { size_t n = fread(conf, 1, sizeof(conf) - 1, rf); conf[n] = 0; fclose(rf); }
    CHECK(strstr(conf, "orient=0") != NULL, "ui.conf: save writes orient=0 after a switch");
    CHECK(!file_exists(UI_CONF_PATH ".tmp"), "ui.conf: no .tmp left behind by the atomic save");
    /* restore portrait for the remaining sections */
    g_orient_portrait = 1;
    ui_config_save();

    /* ---- 9. upload adopt per orientation ---- */
    seed_file(WALLPAPER_CURRENT, 0x44, t0);
    seed_file(WALLPAPER_CURRENT_V, 0x11, t0);
    seed_file(WALLPAPER_PATH, 0x33, t_new);
    seed_file(WALLPAPER_PATH_V, 0x22, t_new);
    /* the adoption itself is screen-independent, but the g_dl_status
     * -> status-label copy only runs while scr_wp is active. */
    show(scr_wp);
    pump(10);
    /* adopt runs on every tick regardless of screen; force the
     * current orientation's CURRENT reload check by polling */
    ui_poll_cb(NULL);
    ui_poll_cb(NULL);
    ui_poll_cb(NULL);
    CHECK(file_first_byte(WALLPAPER_CURRENT) == 0x33,
          "adopt: landscape staging adopted into CURRENT (0x33)");
    CHECK(file_first_byte(WALLPAPER_CURRENT_V) == 0x22,
          "adopt: portrait staging adopted into CURRENT_V (0x22)");
    CHECK(strstr(lv_label_get_text(g_wp_status), "已设为系统壁纸") != NULL,
          "adopt: status says 已设为系统壁纸");

    /* ---- 10. warm-both helpers (paths/URLs only, no network) ---- */
    char u[256];
    CHECK(wp_dl_url_for(0, u, sizeof(u)) && strcmp(u, "https://picsum.photos/800/480") == 0,
          "warm: landscape download URL is picsum 800/480");
    CHECK(wp_dl_url_for(1, u, sizeof(u)) && strcmp(u, "https://picsum.photos/480/800") == 0,
          "warm: portrait download URL is picsum 480/800");
    char p[256];
    wp_current_path(0, p, sizeof(p));
    CHECK(strcmp(p, WALLPAPER_CURRENT) == 0, "warm: current path landscape is current_h.truecolor");
    wp_current_path(1, p, sizeof(p));
    CHECK(strcmp(p, WALLPAPER_CURRENT_V) == 0, "warm: current path portrait is current_v.truecolor");
    wp_net_path_for(0, p, sizeof(p));
    CHECK(strcmp(p, WALLPAPER_NET_FILE) == 0, "warm: net path landscape is net/current_h.jpg");
    wp_net_path_for(1, p, sizeof(p));
    CHECK(strcmp(p, WALLPAPER_NET_FILE_V) == 0, "warm: net path portrait is net/current_v.jpg");
    wp_snap_path_for(1, ".jpg", p, sizeof(p));
    CHECK(strstr(p, "preview_snapshot_v.jpg") != NULL, "warm: snapshot path portrait is preview_snapshot_v.jpg");
    CHECK(g_wp_warmed == 0, "warm: g_wp_warmed starts 0 (no warm-up thread started on host)");

    /* ---- 11. portrait right-edge gesture + landscape control + toast swipe ---- */
    show(scr_time);
    pump(10);
    CHECK(lv_disp_get_rotation(disp) == LV_DISP_ROT_90, "gesture setup: home is portrait");
    press_log(470, 400);   /* logical right edge (x>=440) */
    move_log(400, 400);    /* swipe left 70px */
    release_phys();
    CHECK(lv_scr_act() == scr_menu, "portrait gesture: swipe from the logical right edge opens the menu");
    CHECK(lv_disp_get_rotation(disp) == LV_DISP_ROT_NONE, "portrait gesture: menu is back to landscape rotation");
    /* landscape control: the same logical x must NOT open the menu */
    ui_apply_orientation(0);
    pump(10);
    press_phys(470, 400);
    move_phys(400, 400);
    release_phys();
    CHECK(lv_scr_act() == scr_time, "landscape control: swipe from x=470 (< 760) does NOT open the menu");
    /* toast swipe-down in portrait */
    ui_apply_orientation(1);
    pump(10);
    panel = toast_panel();
    CHECK(panel && lv_obj_has_flag(panel, LV_OBJ_FLAG_HIDDEN), "toast swipe setup: toast starts hidden in portrait");
    press_log(240, 10);    /* logical top strip (y < 48) */
    move_log(240, 70);     /* swipe down 60px */
    release_phys();
    panel = toast_panel();
    CHECK(panel && !lv_obj_has_flag(panel, LV_OBJ_FLAG_HIDDEN), "toast swipe: swipe down from the portrait top strip opens the toast");
    toast_hide();
    pump(5);

    if (failures == 0) printf("ORIENT TEST: all checks passed\n");
    else printf("ORIENT TEST: %d FAILURES\n", failures);
    return failures ? 1 : 0;
}
