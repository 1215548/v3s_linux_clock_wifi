/* Host test for v2.0.4 -- web-upload auto-adopt.
 * Board report 2026-12-01 01:57 (v2.0.3): phone upload works (captive
 * portal auto-redirects, image uploads), but the system wallpaper did
 * NOT update -- the user had to go to the local list and set it by hand.
 *
 * THE GAP: in v2.0.3 the adoption check lived ONLY inside the scr_time
 * branch of ui_poll_cb, so it ran only when the time screen was showing.
 * The whole upload flow happens on scr_wp (enter AP -> phone uploads ->
 * exit AP -> switch back), and the switch never changes screens, so the
 * upload was never noticed until the user happened to go home -- and the
 * wallpaper screen itself gave no sign it had become the wallpaper.
 * v2.0.4 runs wp_upload_watch_tick() on EVERY poll tick regardless of
 * screen: a new upload is adopted within ~200ms of landing, the time
 * screen AND the wallpaper preview reload, and the copy into CURRENT
 * survives the AP->station switch (file-based).
 *
 * Method: real LVGL + real app code, fake /data (run under unshare with
 * tmpfs on /data, like test_shot_cap). Files are 1,536,000-byte
 * TRUE_COLOR filled with one distinct byte each, mtimes set with
 * utimensat (ns precision). ui_poll_cb is called directly (3x per step;
 * the first call is the boot_started no-op). The active screen is
 * scr_wp for cases 0-4 (proves screen-independence) and scr_time for
 * case 5.
 *   0. older upload pre-existing (mtime < CURRENT): no adoption.
 *   1. newer upload while on scr_wp: adopted at once -- CURRENT content
 *      == upload, g_wp_dsc reloaded, status label says 已设为系统壁纸,
 *      log says adopted.
 *   2. same upload, poll again: no re-adoption (CURRENT mtime unchanged).
 *   3. second upload 1ns newer than CURRENT (same second): adopted --
 *      proves ns-precision comparison (1s granularity would drop it).
 *   4. older upload after that: no adoption.
 *   5. newer upload while on scr_time: adopted, time screen reloaded.
 * Build: gcc -O1 -g -I. -Isrc test/test_wp_adopt.c [all src .c except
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

static struct timespec file_mtime(const char *path)
{
    struct stat st;
    struct timespec z = {0, 0};
    if (stat(path, &st) != 0) return z;
    return st.st_mtim;
}

static void poll3(void)
{
    ui_poll_cb(NULL);
    ui_poll_cb(NULL);
    ui_poll_cb(NULL);
}

int main(void)
{
    system("mkdir -p /data/wallpaper");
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

    struct timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    struct timespec t0 = { now.tv_sec - 7200, 0 };        /* CURRENT: 2h ago */
    struct timespec t_old = { now.tv_sec - 10800, 0 };    /* older upload: 3h ago */
    struct timespec t_new = { now.tv_sec - 3600, 0 };     /* newer upload: 1h ago */

    /* ---- case 0: older upload pre-existing -- must NOT adopt ---- */
    seed_file(WALLPAPER_CURRENT, 0x11, t0);
    seed_file(WALLPAPER_PATH, 0x33, t_old);
    build_boot(); build_conn(); build_time(); build_menu();
    build_net(); build_wp(); build_comms(); build_nes();
    build_dev(); build_clock();
    lv_scr_load(scr_wp);
    poll3();
    CHECK(file_first_byte(WALLPAPER_CURRENT) == 0x11,
          "case0/older: CURRENT untouched (still 0x11)");
    CHECK(g_wp_px && g_wp_dsc.data && g_wp_dsc.data[0] == 0x11,
          "case0/older: displayed wallpaper still 0x11");

    /* ---- case 1: newer upload while on scr_wp -- adopt at once ---- */
    seed_file(WALLPAPER_PATH, 0x22, t_new);
    poll3();
    CHECK(file_first_byte(WALLPAPER_CURRENT) == 0x22,
          "case1/newer-on-wp: CURRENT replaced with upload (0x22)");
    CHECK(g_wp_px && g_wp_dsc.data && g_wp_dsc.data[0] == 0x22,
          "case1/newer-on-wp: time-screen image reloaded (0x22)");
    CHECK(lv_img_get_src(g_time_bg) == &g_wp_dsc,
          "case1/newer-on-wp: g_time_bg points at the new image");
    /* v2.0.5: the preview has its own descriptor now (scaled 317x190),
     * no longer &g_wp_dsc -- see test_wp_preview.c for the geometry. */
    CHECK(lv_img_get_src(g_wp_preview) == &g_wp_preview_dsc,
          "case1/newer-on-wp: wp preview points at the new image (preview descriptor)");
    CHECK(g_wp_preview_dsc.header.w == 317 && g_wp_preview_dsc.header.h == 190,
          "case1/newer-on-wp: wp preview descriptor is 317x190");
    pthread_mutex_lock(&g_lock);
    int preview_is_upload = strcmp(g_wp_preview_path, WALLPAPER_PATH) == 0;
    int logged = strstr(g_log, "adopted as current wallpaper") != NULL;
    pthread_mutex_unlock(&g_lock);
    CHECK(preview_is_upload, "case1/newer-on-wp: preview path is the upload file");
    CHECK(strstr(lv_label_get_text(g_wp_status), "已设为系统壁纸") != NULL,
          "case1/newer-on-wp: status says 网页上传成功，已设为系统壁纸");
    CHECK(logged, "case1/newer-on-wp: serial log says adopted as current wallpaper");

    /* ---- case 2: same upload, poll again -- no re-adoption ---- */
    struct timespec cur_mt1 = file_mtime(WALLPAPER_CURRENT);
    poll3();
    struct timespec cur_mt2 = file_mtime(WALLPAPER_CURRENT);
    CHECK(cur_mt1.tv_sec == cur_mt2.tv_sec && cur_mt1.tv_nsec == cur_mt2.tv_nsec,
          "case2/repeat: CURRENT mtime unchanged (no re-copy)");

    /* ---- case 3: second upload 1ns newer than CURRENT (same second) ---- */
    struct timespec cur_mt = file_mtime(WALLPAPER_CURRENT);
    struct timespec t_ns = cur_mt;
    t_ns.tv_nsec += 1;
    if (t_ns.tv_nsec >= 1000000000L) { t_ns.tv_nsec -= 1000000000L; t_ns.tv_sec += 1; }
    seed_file(WALLPAPER_PATH, 0x44, t_ns);
    poll3();
    CHECK(file_first_byte(WALLPAPER_CURRENT) == 0x44,
          "case3/same-second+1ns: CURRENT replaced (ns precision works)");
    CHECK(g_wp_px && g_wp_dsc.data && g_wp_dsc.data[0] == 0x44,
          "case3/same-second+1ns: displayed image reloaded (0x44)");

    /* ---- case 4: older upload after that -- must NOT adopt ---- */
    seed_file(WALLPAPER_PATH, 0x55, t0);
    poll3();
    CHECK(file_first_byte(WALLPAPER_CURRENT) == 0x44,
          "case4/older-after: CURRENT untouched (still 0x44)");
    CHECK(g_wp_px && g_wp_dsc.data && g_wp_dsc.data[0] == 0x44,
          "case4/older-after: displayed image untouched (0x44)");

    /* ---- case 5: newer upload while on scr_time -- still adopted ---- */
    lv_scr_load(scr_time);
    struct timespec t_f = file_mtime(WALLPAPER_CURRENT);
    t_f.tv_sec += 3600;
    seed_file(WALLPAPER_PATH, 0x66, t_f);
    poll3();
    CHECK(file_first_byte(WALLPAPER_CURRENT) == 0x66,
          "case5/newer-on-time: CURRENT replaced with upload (0x66)");
    CHECK(g_wp_px && g_wp_dsc.data && g_wp_dsc.data[0] == 0x66,
          "case5/newer-on-time: time-screen image reloaded (0x66)");

    printf(failures ? "WP_ADOPT TEST: %d FAILURES\n" : "WP_ADOPT TEST: all checks passed\n", failures);
    return failures ? 1 : 0;
}
