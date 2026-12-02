/* Host test for v2.0.5 -- wallpaper preview scaling.
 * Board behaviour before (v2.0.4): the preview img shared g_wp_dsc
 * (800x480) with the time screen, so the 360x190 box showed only the
 * top-left crop of the wallpaper. Worse, previewing a local file called
 * load_truecolor(), which free()d g_wp_px and loaded the preview image
 * into it -- the preview silently replaced the time screen's pixels in
 * memory (wp_list_btn_cb's comment claimed "preview ONLY").
 *
 * v2.0.5: the preview has its own buffer + descriptor
 * (g_wp_preview_px / g_wp_preview_dsc). wp_preview_show() is the single
 * entry for all three preview paths (local list tap, random-download
 * pending preview, web-upload adoption); it scales the image
 * aspect-fit into the 360x190 box with an area-average (box filter)
 * and centers it -- never lv_img_set_zoom, never touching g_wp_px.
 *
 * Method: real LVGL + real app code, fake /data (run under unshare with
 * tmpfs on /data, like test_wp_adopt). Files are 1,536,000-byte
 * TRUE_COLOR; the quadrant / stripe patterns are written as BGRA
 * (the wallpaper file layout: B,G,R,A per pixel).
 *   A. scaler unit cases (direct wp_preview_scale, synthetic buffers):
 *      800x480 -> 317x190; 400x300 -> 253x190; 200x100 stays 200x100
 *      (no upscale); 360x190 stays 360x190; quadrant boundary pixel is
 *      a true blend (R=170/B=85, not a nearest-neighbour pick);
 *      1px stripe pattern averages to ~85 (nearest-neighbour would
 *      give 0 or 255).
 *   B. build-time preview: build_wp shows CURRENT scaled (317x190 at
 *      441,224), g_wp_px untouched.
 *   C. local list tap (real CLICKED event on the list button): preview
 *      shows the tapped file scaled; g_wp_px byte-identical (same
 *      pointer, same checksum); preview path recorded.
 *   D. random-download pending preview (g_pending_preview + poll):
 *      preview shows it; g_wp_px untouched.
 *   E. web-upload adoption (newer upload + poll on scr_wp): CURRENT
 *      adopted, time screen reloaded, preview shows the upload scaled
 *      (src == &g_wp_preview_dsc, 317x190).
 *   F. jpg preview (only if /data/wallpaper/gen.jpg exists -- the
 *      run_asan.sh wrapper generates it with PIL; standalone runs skip
 *      this case): decoded + scaled, centre pixel ~ the solid colour.
 *   G. the test ends by re-showing the quadrant file and dumping
 *      /tmp/wp_preview_out.ppm (P6 RGB); run_asan.sh converts it to PNG
 *      and probes pixels there too.
 * Build: gcc -O1 -g -I. -Isrc test/test_wp_preview.c [all src .c except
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
static int skips = 0;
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

/* pixel (BGRA) at (x,y) of a w-wide buffer */
static uint8_t *px_at(uint8_t *buf, int w, int x, int y)
{
    return buf + ((size_t)y * w + x) * 4;
}

/* fill helpers for synthetic sources (BGRA layout) */
static void fill_uniform(uint8_t *buf, int w, int h, uint8_t b, uint8_t g, uint8_t r)
{
    for (int i = 0; i < w * h; i++) {
        uint8_t *p = buf + (size_t)i * 4;
        p[0] = b; p[1] = g; p[2] = r; p[3] = 0xff;
    }
}
static void fill_quadrant(uint8_t *buf, int w, int h)
{
    /* left half pure red (RGB 255,0,0), right half pure blue (0,0,255) */
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        uint8_t *p = px_at(buf, w, x, y);
        if (x < w / 2) { p[0] = 0; p[1] = 0; p[2] = 255; }
        else           { p[0] = 255; p[1] = 0; p[2] = 0; }
        p[3] = 0xff;
    }
}
static void fill_stripe_b(uint8_t *buf, int w, int h)
{
    /* B channel alternates 0/255 every pixel, R=G=0 */
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        uint8_t *p = px_at(buf, w, x, y);
        p[0] = (x & 1) ? 255 : 0; p[1] = 0; p[2] = 0; p[3] = 0xff;
    }
}

/* write a WALLPAPER_SIZE file from a pattern function; set its mtime */
static void seed_pattern(const char *path, void (*fill)(uint8_t *, int, int), struct timespec mt)
{
    uint8_t *buf = malloc(WALLPAPER_SIZE);
    if (!buf) { printf("FAIL: malloc seed %s\n", path); failures++; return; }
    fill(buf, HOR_RES, VER_RES);
    FILE *f = fopen(path, "wb");
    if (!f) { printf("FAIL: cannot create %s\n", path); failures++; free(buf); return; }
    if (fwrite(buf, 1, WALLPAPER_SIZE, f) != WALLPAPER_SIZE) { printf("FAIL: short write %s\n", path); failures++; }
    fclose(f);
    free(buf);
    struct timespec ts[2] = { mt, mt };
    if (utimensat(AT_FDCWD, path, ts, 0) != 0) { printf("FAIL: utimensat %s\n", path); failures++; }
}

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

static uint32_t buf_sum(const uint8_t *p, size_t n)
{
    uint32_t s = 0;
    for (size_t i = 0; i < n; i++) s = s * 31 + p[i];
    return s;
}

static void poll3(void)
{
    ui_poll_cb(NULL);
    ui_poll_cb(NULL);
    ui_poll_cb(NULL);
}

/* Pump LVGL so layout refreshes run: object coords/sizes are only
 * computed in lv_obj_refr_pos() during a refresh -- without this,
 * lv_obj_get_width/x read 0 even though the size/align styles are set
 * (the board's main loop runs lv_timer_handler() constantly, so this
 * is a test-harness need, not an app bug). Does NOT run ui_poll_cb:
 * its timer is created in main(), which the test never calls. */
static void pump(int n)
{
    for (int i = 0; i < n; i++) { lv_tick_inc(5); lv_timer_handler(); usleep(1000); }
}

static lv_obj_t *find_list_btn(const char *path)
{
    uint32_t n = lv_obj_get_child_cnt(g_wp_list);
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t *b = lv_obj_get_child(g_wp_list, i);
        lv_obj_t *l = lv_obj_get_child(b, 0);
        if (l && strcmp(lv_label_get_text(l), path) == 0) return b;
    }
    return NULL;
}

/* preview buffer pixel (BGRA) at output coords */
static uint8_t *prev_px(int x, int y)
{
    int w = g_wp_preview_dsc.header.w;
    return g_wp_preview_px + ((size_t)y * w + x) * 4;
}

static void dump_ppm(const char *path)
{
    int w = g_wp_preview_dsc.header.w, h = g_wp_preview_dsc.header.h;
    FILE *f = fopen(path, "wb");
    if (!f) { printf("FAIL: cannot write %s\n", path); failures++; return; }
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int i = 0; i < w * h; i++) {
        uint8_t *p = g_wp_preview_px + (size_t)i * 4;
        uint8_t rgb[3] = { p[2], p[1], p[0] };  /* BGRA -> RGB */
        if (fwrite(rgb, 1, 3, f) != 3) break;
    }
    fclose(f);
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
    struct timespec t_old = { now.tv_sec - 10800, 0 };    /* upload file: 3h ago (older, no adopt) */
    struct timespec t_new = { now.tv_sec - 3600, 0 };     /* newer upload: 1h ago */

    const char *LOCAL_A = "/data/wallpaper/local_a.truecolor";  /* quadrant */
    const char *RAND_A = "/data/wallpaper/rand_a.truecolor";    /* uniform 0x44 */
    const char *GEN_JPG = "/data/wallpaper/gen.jpg";            /* solid colour, wrapper-made */

    seed_file(WALLPAPER_CURRENT, 0x11, t0);
    seed_file(WALLPAPER_PATH, 0x99, t_old);
    seed_pattern(LOCAL_A, fill_quadrant, t0);
    seed_file(RAND_A, 0x44, t0);

    build_boot(); build_conn(); build_time(); build_menu();
    build_net(); build_wp(); build_comms(); build_nes();
    build_dev(); build_clock();
    lv_scr_load(scr_wp);
    poll3();
    pump(5);  /* let the layout refresh apply sizes/positions */

    /* ---- B. build-time preview: CURRENT shown scaled ---- */
    CHECK(lv_img_get_src(g_wp_preview) == &g_wp_preview_dsc,
          "B/build: preview src is the preview descriptor (not g_wp_dsc)");
    CHECK(g_wp_preview_dsc.header.w == 317 && g_wp_preview_dsc.header.h == 190,
          "B/build: preview descriptor is 317x190 for 800x480");
    CHECK(g_wp_preview_dsc.data_size == (size_t)317 * 190 * 4,
          "B/build: preview data_size matches 317x190");
    CHECK(g_wp_preview_dsc.data == g_wp_preview_px,
          "B/build: preview descriptor points at the preview buffer");
    CHECK(lv_obj_get_width(g_wp_preview) == 317 && lv_obj_get_height(g_wp_preview) == 190,
          "B/build: preview object sized to the scaled image (317x190)");
    CHECK(lv_obj_get_x(g_wp_preview) == 420 + (360 - 317) / 2 &&
          lv_obj_get_y(g_wp_preview) == 224,
          "B/build: preview object centered in the box (x=441, y=224)");
    CHECK(g_wp_preview_px[0] == 0x11,
          "B/build: preview buffer holds CURRENT (0x11)");
    CHECK(g_wp_px && g_wp_dsc.data && g_wp_dsc.data[0] == 0x11,
          "B/build: time-screen pixels still CURRENT (0x11)");

    uint8_t *px_before = g_wp_px;
    uint32_t sum_before = buf_sum(g_wp_px, WALLPAPER_SIZE);

    /* ---- A. scaler unit cases (synthetic buffers) ---- */
    {
        uint8_t *src = malloc(WALLPAPER_SIZE);
        int ow = 0, oh = 0;
        fill_uniform(src, HOR_RES, VER_RES, 10, 20, 30);
        CHECK(wp_preview_scale(src, HOR_RES, VER_RES, &ow, &oh) && ow == 317 && oh == 190,
              "A1/fit-800x480: 800x480 -> 317x190");
        free(src);
    }
    {
        uint8_t *src = malloc((size_t)400 * 300 * 4);
        int ow = 0, oh = 0;
        fill_uniform(src, 400, 300, 10, 20, 30);
        CHECK(wp_preview_scale(src, 400, 300, &ow, &oh) && ow == 253 && oh == 190,
              "A2/fit-400x300: 400x300 -> 253x190");
        free(src);
    }
    {
        uint8_t *src = malloc((size_t)200 * 100 * 4);
        int ow = 0, oh = 0;
        fill_uniform(src, 200, 100, 10, 20, 30);
        CHECK(wp_preview_scale(src, 200, 100, &ow, &oh) && ow == 200 && oh == 100,
              "A3/small: 200x100 stays 200x100 (no upscale)");
        free(src);
    }
    {
        uint8_t *src = malloc((size_t)360 * 190 * 4);
        int ow = 0, oh = 0;
        fill_uniform(src, 360, 190, 10, 20, 30);
        CHECK(wp_preview_scale(src, 360, 190, &ow, &oh) && ow == 360 && oh == 190,
              "A4/exact: 360x190 stays 360x190");
        free(src);
    }
    {
        /* quadrant 800x480: out pixel (158,95) straddles the red/blue
         * boundary (src x 398,399 red + 400 blue) -> R=170, B=85.
         * Nearest-neighbour would give pure red or pure blue. */
        uint8_t *src = malloc(WALLPAPER_SIZE);
        int ow = 0, oh = 0;
        fill_quadrant(src, HOR_RES, VER_RES);
        CHECK(wp_preview_scale(src, HOR_RES, VER_RES, &ow, &oh) && ow == 317 && oh == 190,
              "A5/quadrant: scales to 317x190");
        uint8_t *p157 = prev_px(157, 95), *p158 = prev_px(158, 95), *p159 = prev_px(159, 95);
        CHECK(p157[2] == 255 && p157[0] == 0, "A5/quadrant: (157,95) pure red");
        CHECK(p158[2] >= 168 && p158[2] <= 172 && p158[0] >= 83 && p158[0] <= 87 && p158[1] == 0,
              "A5/quadrant: (158,95) is a blend R~170 B~85 (area-average, not nearest)");
        CHECK(p159[2] == 0 && p159[0] == 255, "A5/quadrant: (159,95) pure blue");
        free(src);
    }
    {
        /* 1px B stripes: out pixel (158,95) covers src x 398,399,400
         * (B 0,255,0) -> 85. Nearest-neighbour would give 0 or 255. */
        uint8_t *src = malloc(WALLPAPER_SIZE);
        int ow = 0, oh = 0;
        fill_stripe_b(src, HOR_RES, VER_RES);
        CHECK(wp_preview_scale(src, HOR_RES, VER_RES, &ow, &oh) && ow == 317 && oh == 190,
              "A6/stripe: scales to 317x190");
        uint8_t *pc = prev_px(158, 95);
        CHECK(pc[0] >= 80 && pc[0] <= 90 && pc[1] == 0 && pc[2] == 0,
              "A6/stripe: (158,95) B~85 (area-average blend, not 0/255)");
        free(src);
    }

    /* ---- C. local list tap (real CLICKED event) ---- */
    lv_obj_t *btn = find_list_btn(LOCAL_A);
    CHECK(btn != NULL, "C/list-tap: local_a found in the list");
    if (btn) {
        lv_event_send(btn, LV_EVENT_CLICKED, NULL);
        pump(5);  /* apply the new size/position from wp_preview_show */
        CHECK(lv_img_get_src(g_wp_preview) == &g_wp_preview_dsc,
              "C/list-tap: preview src is the preview descriptor");
        CHECK(g_wp_preview_dsc.header.w == 317 && g_wp_preview_dsc.header.h == 190,
              "C/list-tap: preview descriptor 317x190");
        CHECK(lv_obj_get_width(g_wp_preview) == 317 && lv_obj_get_height(g_wp_preview) == 190 &&
              lv_obj_get_x(g_wp_preview) == 441 && lv_obj_get_y(g_wp_preview) == 224,
              "C/list-tap: preview object still 317x190 at (441,224) after re-show");
        uint8_t *p158 = prev_px(158, 95);
        CHECK(p158[2] >= 168 && p158[2] <= 172 && p158[0] >= 83 && p158[0] <= 87,
              "C/list-tap: preview shows the quadrant, boundary blended");
        pthread_mutex_lock(&g_lock);
        int path_ok = strcmp(g_wp_preview_path, LOCAL_A) == 0;
        pthread_mutex_unlock(&g_lock);
        CHECK(path_ok, "C/list-tap: preview path recorded (for 设为壁纸)");
        CHECK(strstr(lv_label_get_text(g_wp_status), "已选预览") != NULL,
              "C/list-tap: status says 已选预览");
        CHECK(g_wp_px == px_before && buf_sum(g_wp_px, WALLPAPER_SIZE) == sum_before,
              "C/list-tap: g_wp_px byte-identical (time screen untouched by preview)");
    }

    /* ---- D. random-download pending preview ---- */
    pthread_mutex_lock(&g_lock);
    snprintf(g_pending_preview, sizeof(g_pending_preview), "%s", RAND_A);
    pthread_mutex_unlock(&g_lock);
    poll3();
    CHECK(g_wp_preview_px[0] == 0x44,
          "D/pending-preview: preview buffer holds the random file (0x44)");
    CHECK(lv_img_get_src(g_wp_preview) == &g_wp_preview_dsc,
          "D/pending-preview: preview src is the preview descriptor");
    pthread_mutex_lock(&g_lock);
    int path_ok = strcmp(g_wp_preview_path, RAND_A) == 0;
    pthread_mutex_unlock(&g_lock);
    CHECK(path_ok, "D/pending-preview: preview path recorded");
    CHECK(g_wp_px == px_before && buf_sum(g_wp_px, WALLPAPER_SIZE) == sum_before,
          "D/pending-preview: g_wp_px byte-identical (time screen untouched)");

    /* ---- E. web-upload adoption on scr_wp ---- */
    seed_file(WALLPAPER_PATH, 0x66, t_new);
    poll3();
    CHECK(file_first_byte(WALLPAPER_CURRENT) == 0x66,
          "E/adopt: CURRENT replaced with upload (0x66)");
    CHECK(g_wp_px && g_wp_dsc.data && g_wp_dsc.data[0] == 0x66,
          "E/adopt: time-screen image reloaded (0x66)");
    CHECK(lv_img_get_src(g_wp_preview) == &g_wp_preview_dsc,
          "E/adopt: preview src is the preview descriptor");
    CHECK(g_wp_preview_dsc.header.w == 317 && g_wp_preview_dsc.header.h == 190,
          "E/adopt: preview descriptor 317x190");
    CHECK(g_wp_preview_px[0] == 0x66,
          "E/adopt: preview buffer holds the upload (0x66)");
    pthread_mutex_lock(&g_lock);
    int preview_is_upload = strcmp(g_wp_preview_path, WALLPAPER_PATH) == 0;
    pthread_mutex_unlock(&g_lock);
    CHECK(preview_is_upload, "E/adopt: preview path is the upload file");
    CHECK(strstr(lv_label_get_text(g_wp_status), "已设为系统壁纸") != NULL,
          "E/adopt: status says 网页上传成功，已设为系统壁纸");

    /* snapshot again: adoption legitimately changed g_wp_px */
    px_before = g_wp_px;
    sum_before = buf_sum(g_wp_px, WALLPAPER_SIZE);

    /* ---- F. jpg preview (wrapper-generated fixture only) ---- */
    if (file_exists(GEN_JPG)) {
        CHECK(wp_preview_show(GEN_JPG) == 1, "F/jpg: wp_preview_show(gen.jpg) succeeds");
        CHECK(g_wp_preview_dsc.header.w == 317 && g_wp_preview_dsc.header.h == 190,
              "F/jpg: preview descriptor 317x190");
        uint8_t *pc = prev_px(158, 95);
        /* solid RGB (200,30,40) -> BGRA (40,30,200); JPEG lossy, allow +-12 */
        CHECK(abs((int)pc[0] - 40) <= 12 && abs((int)pc[1] - 30) <= 12 &&
              abs((int)pc[2] - 200) <= 12,
              "F/jpg: centre pixel ~ solid colour (40,30,200) BGRA");
        CHECK(g_wp_px == px_before && buf_sum(g_wp_px, WALLPAPER_SIZE) == sum_before,
              "F/jpg: g_wp_px byte-identical after jpg preview");
    } else {
        skips++;
        printf("SKIP: F/jpg (no /data/wallpaper/gen.jpg fixture; run via run_asan.sh)\n");
    }

    /* ---- G. dump the quadrant preview for the PNG pixel probes ---- */
    CHECK(wp_preview_show(LOCAL_A) == 1, "G/dump: re-show quadrant for the PNG");
    dump_ppm("/tmp/wp_preview_out.ppm");

    printf(failures ? "WP_PREVIEW TEST: %d FAILURES (%d skipped)\n"
                    : "WP_PREVIEW TEST: all checks passed (%d skipped)\n",
           failures, skips);
    return failures ? 1 : 0;
}
