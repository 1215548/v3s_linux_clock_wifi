/* Host test for v2.1 BMP screenshots in the wallpaper list.
 * Part 1 (pure loader, no LVGL): bmp_to_truecolor() on fixtures written
 * here -- 4x2 bottom-up, 4x2 top-down, 800x480 gradient, and invalid
 * files (text, truncated, 32-bit) which must fail.
 * Part 2 (LVGL, fake /data under unshare tmpfs -- see run_asan.sh):
 * the wallpaper list shows .bmp screenshots newest-first (PPM excluded),
 * wp_local_count() does NOT count them, tapping one previews it (the
 * snapshot is the .bmp snapshot), and 设为壁纸 applies it.
 * Build: gcc -O1 -g -I. -Isrc test/test_bmp.c $(ls src/*.c | grep -v main.c)
 *        $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c
 *        lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm
 * Exit 0 = all checks pass. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "common.h"
#include "wallpaper.h"
#include "screenshot.h"

static int failures = 0;
#define CHECK(cond, msg) do { \
    if (cond) printf("PASS: %s\n", msg); \
    else { printf("FAIL: %s\n", msg); failures++; } \
} while (0)

/* ---- BMP fixture writer (image coords: y=0 is the TOP row) ---- */
static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }

static void write_bmp(const char *path, int w, int h, int top_down,
                      void (*px)(int x, int y, uint8_t *bgr))
{
    size_t stride = ((size_t)w * 3 + 3) & ~(size_t)3;
    size_t datasz = stride * (size_t)h;
    FILE *f = fopen(path, "wb");
    uint8_t hdr[54] = {0};
    hdr[0] = 'B'; hdr[1] = 'M';
    put32(hdr + 2, (uint32_t)(54 + datasz));
    put32(hdr + 10, 54);
    put32(hdr + 14, 40);
    put32(hdr + 18, (uint32_t)w);
    put32(hdr + 22, (uint32_t)(top_down ? -h : h));
    put16(hdr + 26, 1);
    put16(hdr + 28, 24);
    put32(hdr + 30, 0);
    put32(hdr + 34, (uint32_t)datasz);
    fwrite(hdr, 1, 54, f);
    uint8_t *row = calloc(1, stride);
    for (int fr = 0; fr < h; fr++) {
        int y = top_down ? fr : (h - 1 - fr);   /* file row -> image row */
        for (int x = 0; x < w; x++) {
            uint8_t bgr[3];
            px(x, y, bgr);
            row[x * 3 + 0] = bgr[0]; row[x * 3 + 1] = bgr[1]; row[x * 3 + 2] = bgr[2];
        }
        fwrite(row, 1, stride, f);
    }
    free(row);
    fclose(f);
}
static void px_small(int x, int y, uint8_t *bgr)
{
    bgr[0] = (uint8_t)(x * 40 + 10);   /* B */
    bgr[1] = (uint8_t)(y * 100 + 20);  /* G */
    bgr[2] = (uint8_t)((x * 3 + y * 7) % 256);  /* R */
}
static void px_grad(int x, int y, uint8_t *bgr)
{
    bgr[0] = (uint8_t)(x % 256);
    bgr[1] = (uint8_t)(y % 256);
    bgr[2] = (uint8_t)((x + y) % 256);
}
/* read one BGRA pixel from a .truecolor file (800x480) */
static int tc_pixel(const char *path, int x, int y, uint8_t out[4])
{
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    if (fseek(f, (long)((size_t)y * 800 + x) * 4, SEEK_SET) != 0) { fclose(f); return 0; }
    int ok = fread(out, 1, 4, f) == 4;
    fclose(f);
    return ok;
}

static int part1(void)
{
    const char *dir = "/tmp/bmp_test";
    mkdir(dir, 0777);
    char p4[128], p4t[128], pbig[128], ptxt[128], ptrunc[128], p32[128];
    snprintf(p4, sizeof(p4), "%s/s4.bmp", dir);
    snprintf(p4t, sizeof(p4t), "%s/s4t.bmp", dir);
    snprintf(pbig, sizeof(pbig), "%s/big.bmp", dir);
    snprintf(ptxt, sizeof(ptxt), "%s/t.txt", dir);
    snprintf(ptrunc, sizeof(ptrunc), "%s/trunc.bmp", dir);
    snprintf(p32, sizeof(p32), "%s/b32.bmp", dir);
    write_bmp(p4, 4, 2, 0, px_small);
    write_bmp(p4t, 4, 2, 1, px_small);
    write_bmp(pbig, 800, 480, 0, px_grad);
    FILE *f = fopen(ptxt, "w"); fputs("hello, not a bmp", f); fclose(f);

    char out[128];
    snprintf(out, sizeof(out), "%s/o.truecolor", dir);
    uint8_t px[4];

    /* 4x2 bottom-up: output (0,0) samples source (0,0); (799,479) -> (3,1) */
    CHECK(bmp_to_truecolor(p4, out) == 1, "BMP loader: 4x2 bottom-up decodes");
    CHECK(tc_pixel(out, 0, 0, px) && px[0] == 10 && px[1] == 20 && px[2] == 0 && px[3] == 0xff,
          "BMP loader: 4x2 pixel (0,0) = B10 G20 R0 A255");
    CHECK(tc_pixel(out, 799, 479, px) && px[0] == 130 && px[1] == 120 && px[2] == 16 && px[3] == 0xff,
          "BMP loader: 4x2 pixel (799,479) = source (3,1) B130 G120 R16");
    CHECK(tc_pixel(out, 400, 240, px) && px[0] == 90 && px[1] == 120 && px[2] == 13,
          "BMP loader: 4x2 centre pixel (400,240) = source (2,1)");
    /* 4x2 top-down: same image, same pixels */
    CHECK(bmp_to_truecolor(p4t, out) == 1, "BMP loader: 4x2 top-down decodes");
    CHECK(tc_pixel(out, 0, 0, px) && px[0] == 10 && px[1] == 20 && px[2] == 0,
          "BMP loader: top-down pixel (0,0) matches bottom-up");
    CHECK(tc_pixel(out, 799, 479, px) && px[0] == 130 && px[1] == 120 && px[2] == 16,
          "BMP loader: top-down pixel (799,479) matches bottom-up");
    /* 800x480 gradient, 1:1 */
    CHECK(bmp_to_truecolor(pbig, out) == 1, "BMP loader: 800x480 gradient decodes");
    struct stat st;
    CHECK(stat(out, &st) == 0 && st.st_size == WALLPAPER_SIZE, "BMP loader: output is exactly 1536000 bytes");
    CHECK(tc_pixel(out, 0, 0, px) && px[0] == 0 && px[1] == 0 && px[2] == 0, "BMP loader: gradient (0,0)");
    CHECK(tc_pixel(out, 799, 0, px) && px[0] == 31 && px[1] == 0 && px[2] == 31, "BMP loader: gradient (799,0)");
    CHECK(tc_pixel(out, 0, 479, px) && px[0] == 0 && px[1] == 223 && px[2] == 223, "BMP loader: gradient (0,479)");
    CHECK(tc_pixel(out, 400, 300, px) && px[0] == 144 && px[1] == 44 && px[2] == 188, "BMP loader: gradient (400,300)");
    /* invalid inputs must fail */
    CHECK(bmp_to_truecolor(ptxt, out) == 0, "BMP loader: text file rejected");
    CHECK(bmp_to_truecolor("/tmp/bmp_test/nope.bmp", out) == 0, "BMP loader: missing file rejected");
    /* truncated: valid header, 10 bytes of pixel data */
    f = fopen(p4, "rb");
    uint8_t hdr[54]; size_t hn = fread(hdr, 1, 54, f); fclose(f);
    f = fopen(ptrunc, "wb"); fwrite(hdr, 1, hn, f); uint8_t ten[10] = {0}; fwrite(ten, 1, 10, f); fclose(f);
    CHECK(bmp_to_truecolor(ptrunc, out) == 0, "BMP loader: truncated file rejected");
    /* 32-bit: same 4x2 but bpp=32 */
    write_bmp(p32, 4, 2, 0, px_small);
    f = fopen(p32, "r+b"); fseek(f, 28, SEEK_SET); uint8_t b32[2] = {32, 0}; fwrite(b32, 1, 2, f); fclose(f);
    CHECK(bmp_to_truecolor(p32, out) == 0, "BMP loader: 32-bit BMP rejected");
    return 0;
}

/* ---- part 2: LVGL list + preview + apply ---- */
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
static void tap(int x, int y)
{
    stage_pt.x = x; stage_pt.y = y;
    stage_state = LV_INDEV_STATE_PR; pump(8);
    stage_state = LV_INDEV_STATE_REL; pump(8);
}

static int part2(void)
{
    mkdir("/data", 0777);
    mkdir("/data/wallpaper", 0777);
    mkdir("/data/screenshots", 0777);
    /* one F member (a .truecolor file) */
    FILE *f = fopen("/data/wallpaper/saved_test.truecolor", "wb");
    uint8_t *z = calloc(1, WALLPAPER_SIZE);
    fwrite(z, 1, WALLPAPER_SIZE, f); fclose(f); free(z);
    /* two screenshot BMPs + one PPM (excluded) + one text file (excluded) */
    write_bmp("/data/screenshots/screenshot_20261201_120000.bmp", 800, 480, 0, px_grad);
    write_bmp("/data/screenshots/screenshot_20261201_110000.bmp", 800, 480, 0, px_grad);
    f = fopen("/data/screenshots/screenshot_20261201_130000.ppm", "w");
    fputs("P6\n800 480\n255\n", f); fclose(f);
    f = fopen("/data/screenshots/notes.txt", "w"); fputs("x", f); fclose(f);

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
    lv_scr_load(scr_wp);
    pump(10);

    /* list contents */
    char labels[16][128]; int nlab = 0;
    lv_obj_t *shot120 = NULL, *shot110 = NULL;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(g_wp_list) && nlab < 16; i++) {
        lv_obj_t *btn = lv_obj_get_child(g_wp_list, i);
        lv_obj_t *l = lv_obj_get_child(btn, 0);
        if (!l) continue;
        const char *t = lv_label_get_text(l);
        snprintf(labels[nlab], sizeof(labels[nlab]), "%s", t);
        if (strcmp(t, "[截图] screenshot_20261201_120000.bmp") == 0) shot120 = btn;
        if (strcmp(t, "[截图] screenshot_20261201_110000.bmp") == 0) shot110 = btn;
        nlab++;
    }
    CHECK(shot120 != NULL, "wallpaper list shows the 12:00 screenshot ([截图] ...120000.bmp)");
    CHECK(shot110 != NULL, "wallpaper list shows the 11:00 screenshot ([截图] ...110000.bmp)");
    int idx120 = -1, idx110 = -1, found_ppm = 0, found_txt = 0, found_f = 0;
    for (int i = 0; i < nlab; i++) {
        if (strstr(labels[i], "120000.bmp")) idx120 = i;
        if (strstr(labels[i], "110000.bmp")) idx110 = i;
        if (strstr(labels[i], ".ppm")) found_ppm = 1;
        if (strstr(labels[i], "notes.txt")) found_txt = 1;
        if (strstr(labels[i], "saved_test.truecolor")) found_f = 1;
    }
    CHECK(idx120 >= 0 && idx110 >= 0 && idx120 < idx110, "screenshots listed newest-first (12:00 before 11:00)");
    CHECK(!found_ppm, "PPM screenshot is NOT in the list (BMP only)");
    CHECK(!found_txt, "non-image file is NOT in the list");
    CHECK(found_f, "F member still listed alongside the screenshots");
    CHECK(wp_local_count() == 1, "wp_local_count()==1: screenshots NOT counted toward the F cap");
    CHECK(wp_is_f_member("/data/screenshots/screenshot_20261201_120000.bmp") == 0,
          "screenshot path is not an F member");

    /* tap the 12:00 screenshot row -> preview */
    lv_area_t a; lv_obj_get_coords(shot120, &a);
    tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2);
    pump(10);
    char cur[256], snap[256];
    pthread_mutex_lock(&g_lock);
    snprintf(cur, sizeof(cur), "%s", g_wp_preview_path);
    snprintf(snap, sizeof(snap), "%s", g_wp_preview_snap);
    pthread_mutex_unlock(&g_lock);
    CHECK(strcmp(cur, "/data/screenshots/screenshot_20261201_120000.bmp") == 0,
          "tapping a screenshot previews it (g_wp_preview_path is the screenshot)");
    CHECK(strcmp(snap, WP_PREVIEW_SNAP_BMP) == 0,
          "screenshot preview snapshots to preview_snapshot.bmp");
    FILE *sf = fopen(WP_PREVIEW_SNAP_BMP, "rb");
    int is_bmp = 0;
    if (sf) { uint8_t m[2]; is_bmp = fread(m, 1, 2, sf) == 2 && m[0] == 'B' && m[1] == 'M'; fclose(sf); }
    CHECK(is_bmp, "the .bmp snapshot file exists and starts with BM");
    CHECK(g_wp_preview_dsc.header.w == 317 && g_wp_preview_dsc.header.h == 190,
          "screenshot preview scaled to 317x190 in the preview box");

    /* 设为壁纸 applies the snapshot */
    wp_apply_btn_cb(NULL);
    pump(5);
    struct stat st;
    CHECK(stat(WALLPAPER_CURRENT, &st) == 0 && st.st_size == WALLPAPER_SIZE,
          "设为壁纸 writes WALLPAPER_CURRENT (1536000 bytes) from the screenshot");
    CHECK(strstr(lv_label_get_text(g_wp_status), "已设为壁纸") != NULL,
          "status line confirms the screenshot was applied");
    CHECK(g_wp_px != NULL, "time-screen pixels loaded from the applied screenshot");
    return 0;
}

int main(void)
{
    part1();
    part2();
    printf(failures ? "BMP TEST: %d FAILURES\n" : "BMP TEST: all checks passed\n", failures);
    return failures ? 1 : 0;
}
