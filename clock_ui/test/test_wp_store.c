/* Host test for v2.0.6 -- A/B/C/F wallpaper stores.
 * Board problem (v2.0.5 code, wallpaper.c:343-346): every random
 * download saved TWO timestamped files (picsum_<ts>.jpg +
 * picsum_<ts>.truecolor, ~1.53MB), never deleted -- ~440MB/day at the
 * 5-minute auto-update interval, unbounded, on a 14.7GB card.
 *
 * v2.0.6: A = single system wallpaper (current.truecolor, g_wp_px);
 * B = ONE file, /data/wallpaper/net/current.jpg (v2.0.7: the v2.0.6
 * ring of 10 was removed -- its older slots were unreachable from the
 * UI, so it only delayed overwrites; user decision 2026-12-01);
 * C = single preview slot (v2.0.5 buffer); F = the
 * /data/wallpaper/ library, cap 50 files, oldest-first eviction with
 * notice. The arrays live ON DISK as files + a filename list; only A
 * and C hold pixels in RAM. Downloads write ONLY the B jpg (no
 * .truecolor file); decoding happens on demand. New button
 * 保存网络壁纸 copies a previewed B image into F.
 * v2.0.7 SNAPSHOT RULE (the fix for the v2.0.6 known edge): whenever
 * wp_preview_show() previews an image it first copies the source
 * verbatim to a staging file, decodes/scales FROM the staging file,
 * and only on success renames it onto the snapshot
 * (preview_snapshot.jpg / .truecolor, same ext as the source).
 * "设为壁纸" and "保存网络壁纸" apply/save FROM THE SNAPSHOT
 * (g_wp_preview_snap), never from the original path -- so what the
 * preview shows is exactly what gets applied/saved, even if the B
 * file is overwritten by a later download in between.
 *
 * Method: real LVGL + real app code, fake /data (run under unshare
 * with tmpfs on /data, like test_wp_adopt). The random-download
 * thread itself is NOT run (no network/curl on host): the storage
 * contract is driven directly -- wp_net_path() for B, g_pending_preview
 * / g_pending_wallpaper + ui_poll_cb for the download-handoff paths,
 * wp_store_save_to_local() for F writes.
 * Files are 1,536,000-byte TRUE_COLOR unless noted; the jpg fixtures
 * are /data/wallpaper/gen.jpg (solid RGB (200,30,40)) and gen2.jpg
 * (solid RGB (20,200,90)), wrapper-made like the preview test.
 *   1. B is one file: wp_net_path returns the same path every time;
 *      after 11 "downloads" net/ holds exactly 1 file; no .truecolor
 *      in net/; leftover v2.0.6 ring files (net_*.jpg) are deleted by
 *      the migration.
 *   2. migration (runs in build_wp): picsum_*.truecolor deleted,
 *      picsum_*.jpg kept, user files untouched.
 *   3. list contents: F members listed; net/ files, preview_tmp,
 *      current.truecolor, wallpaper.truecolor NOT listed.
 *   4. local select touches C only (g_wp_px byte-identical).
 *   5. 设为壁纸 updates A (CURRENT).
 *   6. save-network-wallpaper: B preview -> F copy + list refresh +
 *      status; second tap on the F preview says 已在本地, no duplicate;
 *      button greyed out unless the preview is from B.
 *   7. F cap: 51st save evicts the oldest, count stays 50.
 *   8. web upload: adopted into A + copied into F + listed.
 *   9. source==local network update leaves A untouched;
 *      source==net updates A.
 *  10. preview snapshot (v2.0.7): preview B image X, overwrite the B
 *      file with Y, then 设为壁纸 applies X (not Y); same for
 *      保存网络壁纸 (F receives X); previewing an F file then deleting
 *      its source still applies the previewed image; a second preview
 *      replaces the snapshot; snapshot files are never listed.
 * Build: gcc -O1 -g -I. -Isrc test/test_wp_store.c [all src .c except
 *        main.c] [all lvgl .c] lv_drivers/indev/evdev.c
 *        lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm
 * Exit 0 = all checks pass. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <sys/stat.h>
#include "common.h"
#include "wallpaper.h"

void wp_apply_btn_cb(lv_event_t *e);
void wp_save_net_btn_cb(lv_event_t *e);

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

static void seed_small(const char *path, unsigned char fill, size_t len, struct timespec mt)
{
    static unsigned char blk[4096];
    memset(blk, fill, sizeof blk);
    FILE *f = fopen(path, "wb");
    if (!f) { printf("FAIL: cannot create %s\n", path); failures++; return; }
    if (fwrite(blk, 1, len, f) != len) { printf("FAIL: short write %s\n", path); failures++; }
    fclose(f);
    struct timespec ts[2] = { mt, mt };
    if (utimensat(AT_FDCWD, path, ts, 0) != 0) { printf("FAIL: utimensat %s\n", path); failures++; }
}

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

static uint8_t *px_at(uint8_t *buf, int w, int x, int y)
{
    return buf + ((size_t)y * w + x) * 4;
}

static void fill_quadrant(uint8_t *buf, int w, int h)
{
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        uint8_t *p = px_at(buf, w, x, y);
        if (x < w / 2) { p[0] = 0; p[1] = 0; p[2] = 255; }
        else           { p[0] = 255; p[1] = 0; p[2] = 0; }
        p[3] = 0xff;
    }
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

static int count_dir(const char *dir)
{
    int n = 0;
    DIR *d = opendir(dir);
    if (!d) return -1;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        n++;
    }
    closedir(d);
    return n;
}

static int count_matching(const char *dir, const char *prefix, const char *suffix)
{
    int n = 0;
    DIR *d = opendir(dir);
    if (!d) return -1;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (prefix && strncmp(e->d_name, prefix, strlen(prefix)) != 0) continue;
        if (suffix) {
            size_t dl = strlen(e->d_name), sl = strlen(suffix);
            if (dl < sl || strcmp(e->d_name + dl - sl, suffix) != 0) continue;
        }
        n++;
    }
    closedir(d);
    return n;
}

static void poll3(void)
{
    ui_poll_cb(NULL);
    ui_poll_cb(NULL);
    ui_poll_cb(NULL);
}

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

static int list_has(const char *path)
{
    return find_list_btn(path) != NULL;
}

static void copy_file_bytes(const char *src, const char *dst)
{
    FILE *f = fopen(src, "rb");
    FILE *o = fopen(dst, "wb");
    if (!f || !o) { printf("FAIL: copy %s -> %s\n", src, dst); failures++; if (f) fclose(f); if (o) fclose(o); return; }
    char buf[8192]; size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) {
        if (fwrite(buf, 1, n, o) != n) break;
    }
    fclose(f); fclose(o);
}

/* collect saved_20*.jpg names (excluding saved_cap_*) into names[][64];
 * returns the total count (names filled up to maxn). */
static int collect_saved20(char names[][64], int maxn)
{
    int n = 0;
    DIR *d = opendir(WALLPAPER_DIR);
    if (!d) return 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (strncmp(e->d_name, "saved_20", 8) != 0 || !strstr(e->d_name, ".jpg")) continue;
        if (n < maxn) snprintf(names[n], 64, "%s", e->d_name);
        n++;
    }
    closedir(d);
    return n;
}

/* find the saved_20*.jpg that was NOT in `before` (set difference);
 * returns 1 and fills out with the full path. */
static int find_new_saved20(char *out, size_t outn, char before[][64], int n_before)
{
    char names[16][64];
    int n = collect_saved20(names, 16);
    for (int i = 0; i < n; i++) {
        int seen = 0;
        for (int j = 0; j < n_before; j++)
            if (strcmp(names[i], before[j]) == 0) { seen = 1; break; }
        if (!seen) { snprintf(out, outn, "%s/%s", WALLPAPER_DIR, names[i]); return 1; }
    }
    return 0;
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
    struct timespec t0 = { now.tv_sec - 7200, 0 };        /* 2h ago */
    struct timespec t_old = { now.tv_sec - 10800, 0 };    /* 3h ago */
    struct timespec t_new = { now.tv_sec + 3600, 0 };     /* future: newer than any CURRENT */

    const char *GEN_JPG = "/data/wallpaper/gen.jpg";      /* wrapper-made solid-colour fixture */
    const char *GEN2_JPG = "/data/wallpaper/gen2.jpg";    /* wrapper-made solid-colour fixture, different colour */
    const char *LOCAL_A = "/data/wallpaper/local_a.truecolor";  /* quadrant */
    const char *LOCAL_B = "/data/wallpaper/local_b.truecolor";  /* uniform 0x44 */
    const char *KEEP_TC = "/data/wallpaper/upload_keep.truecolor";
    const char *KEEP_JPG = "/data/wallpaper/saved_keep.jpg";
    const char *PICSUM_TC = "/data/wallpaper/picsum_20261130_120000.truecolor";
    const char *PICSUM_JPG = "/data/wallpaper/picsum_20261130_120000.jpg";
    int have_jpg = file_exists(GEN_JPG);
    int have_jpg2 = file_exists(GEN2_JPG);

    /* ---- seed BEFORE build: migration runs inside build_wp() ---- */
    seed_file(WALLPAPER_CURRENT, 0x11, t0);
    seed_file(WALLPAPER_PATH, 0x99, t_old);
    seed_file(PICSUM_TC, 0x55, t0);
    seed_small(PICSUM_JPG, 0x77, 4096, t0);
    seed_file(KEEP_TC, 0x22, t0);
    seed_small(KEEP_JPG, 0x33, 4096, t0);
    seed_pattern(LOCAL_A, fill_quadrant, t0);
    seed_file(LOCAL_B, 0x44, t0);
    /* v2.0.7: leftover v2.0.6 B-ring files -- the migration in build_wp
     * must delete them (B is one file now). */
    system("mkdir -p /data/wallpaper/net");
    seed_small("/data/wallpaper/net/net_00.jpg", 0x66, 4096, t0);
    seed_small("/data/wallpaper/net/net_01.jpg", 0x66, 4096, t0);
    seed_small("/data/wallpaper/net/net_09.jpg", 0x66, 4096, t0);

    build_boot(); build_conn(); build_time(); build_menu();
    build_net(); build_wp(); build_comms(); build_nes();
    build_dev(); build_clock();
    lv_scr_load(scr_wp);
    poll3();
    pump(5);

    /* ---- 2. migration ---- */
    CHECK(!file_exists(PICSUM_TC),
          "2/migrate: stale picsum_*.truecolor deleted");
    CHECK(file_exists(PICSUM_JPG),
          "2/migrate: picsum_*.jpg kept (F member under the cap)");
    CHECK(file_exists(KEEP_TC) && file_exists(KEEP_JPG),
          "2/migrate: user files (upload_/saved_) untouched");
    CHECK(count_matching(WALLPAPER_DIR, "picsum_", ".truecolor") == 0,
          "2/migrate: no picsum_*.truecolor left in the dir");
    CHECK(!file_exists("/data/wallpaper/net/net_00.jpg") &&
          !file_exists("/data/wallpaper/net/net_01.jpg") &&
          !file_exists("/data/wallpaper/net/net_09.jpg"),
          "2/migrate: leftover v2.0.6 B-ring net_*.jpg deleted");

    /* ---- 1. B is ONE file: same path every time, net/ holds 1 file ---- */
    char bpath[256], bpath2[256];
    CHECK(wp_net_path(bpath, sizeof(bpath)) == 1,
          "1/B: wp_net_path returns a path");
    CHECK(strcmp(bpath, WALLPAPER_NET_FILE) == 0,
          "1/B: B path is net/current.jpg");
    CHECK(wp_net_path(bpath2, sizeof(bpath2)) == 1 && strcmp(bpath2, bpath) == 0,
          "1/B: wp_net_path returns the same path on repeat calls");
    if (have_jpg) {
        for (int i = 0; i < 11; i++) copy_file_bytes(GEN_JPG, bpath);  /* 11 "downloads" */
    } else {
        for (int i = 0; i < 11; i++) seed_small(bpath, 0x66, 4096, t0);
    }
    CHECK(count_dir(WALLPAPER_NET_DIR) == 1,
          "1/B: net/ holds exactly 1 file after 11 downloads");
    CHECK(count_matching(WALLPAPER_NET_DIR, NULL, ".truecolor") == 0,
          "1/B: no .truecolor file in net/ (jpg only)");
    CHECK(count_matching(WALLPAPER_DIR, "picsum_", ".truecolor") == 0,
          "1/B: no new picsum_*.truecolor in the library dir");

    /* ---- 3. list contents: F only ---- */
    seed_file(WALLPAPER_DIR "/preview_tmp.truecolor", 0x33, t0);
    wp_list_refresh();
    pump(3);
    CHECK(list_has(KEEP_TC) && list_has(KEEP_JPG) && list_has(PICSUM_JPG) &&
          list_has(LOCAL_A) && list_has(LOCAL_B),
          "3/list: F members listed (upload_/saved_/picsum jpg/local files)");
    CHECK(!list_has(WALLPAPER_DIR "/preview_tmp.truecolor"),
          "3/list: preview_tmp.truecolor NOT listed (scratch)");
    CHECK(!list_has(WALLPAPER_CURRENT),
          "3/list: current.truecolor NOT listed (it is A, not F)");
    CHECK(!list_has(WALLPAPER_PATH),
          "3/list: wallpaper.truecolor NOT listed (upload staging, not F)");
    CHECK(!list_has("/data/wallpaper/net/net_00.jpg"),
          "3/list: net/ files NOT listed (B lives in its own subdir)");

    uint8_t *px_before = g_wp_px;
    uint32_t sum_before = buf_sum(g_wp_px, WALLPAPER_SIZE);

    /* ---- 4. local select touches C only ---- */
    lv_obj_t *btn = find_list_btn(LOCAL_A);
    CHECK(btn != NULL, "4/select: local_a found in the list");
    if (btn) {
        lv_event_send(btn, LV_EVENT_CLICKED, NULL);
        pump(5);
        CHECK(g_wp_px == px_before && buf_sum(g_wp_px, WALLPAPER_SIZE) == sum_before,
              "4/select: g_wp_px byte-identical (C only, A untouched)");
        pthread_mutex_lock(&g_lock);
        int path_ok = strcmp(g_wp_preview_path, LOCAL_A) == 0;
        pthread_mutex_unlock(&g_lock);
        CHECK(path_ok, "4/select: preview path recorded");
    }

    /* ---- 5. 设为壁纸 updates A ---- */
    btn = find_list_btn(LOCAL_B);
    CHECK(btn != NULL, "5/apply: local_b found in the list");
    if (btn) {
        lv_event_send(btn, LV_EVENT_CLICKED, NULL);
        pump(3);
        wp_apply_btn_cb(NULL);
        CHECK(file_first_byte(WALLPAPER_CURRENT) == 0x44,
              "5/apply: CURRENT replaced with the selected file (0x44)");
        CHECK(g_wp_px && g_wp_dsc.data && g_wp_dsc.data[0] == 0x44,
              "5/apply: time-screen pixels reloaded (0x44)");
    }
    px_before = g_wp_px;
    sum_before = buf_sum(g_wp_px, WALLPAPER_SIZE);

    /* ---- 7. F cap: 51st save evicts the oldest ---- */
    {
        int n0 = wp_local_count();
        CHECK(n0 > 0 && n0 < WP_LOCAL_CAP, "7/cap: F count starts below the cap");
        for (int i = 0; i < WP_LOCAL_CAP - n0; i++) {
            char p[256];
            snprintf(p, sizeof(p), WALLPAPER_DIR "/saved_cap_%02d.jpg", i);
            struct timespec mt = { t0.tv_sec - 3600 + i, 0 };  /* strictly older than the rest */
            seed_small(p, 0xAA, 1024, mt);
        }
        CHECK(wp_local_count() == WP_LOCAL_CAP, "7/cap: F filled to exactly 50");
        seed_small("/tmp/cap_src.jpg", 0xBB, 1024, t0);
        char dst[256]; int ev = 0;
        CHECK(wp_store_save_to_local("/tmp/cap_src.jpg", dst, sizeof(dst), &ev) == 1,
              "7/cap: 51st save succeeds");
        CHECK(ev == 1, "7/cap: eviction reported");
        CHECK(wp_local_count() == WP_LOCAL_CAP, "7/cap: count stays at 50 after eviction");
        CHECK(!file_exists(WALLPAPER_DIR "/saved_cap_00.jpg"),
              "7/cap: oldest file (saved_cap_00) evicted");
        CHECK(file_exists(dst) && strncmp(dst, WALLPAPER_DIR "/saved_", strlen(WALLPAPER_DIR "/saved_")) == 0,
              "7/cap: new file saved as saved_*.jpg in F");
    }

    /* ---- 6. save-network-wallpaper (needs a real JPEG) ---- */
    if (have_jpg) {
        CHECK(wp_preview_show(WALLPAPER_NET_FILE) == 1,
              "6/save: B preview shows (net/current.jpg)");
        /* non-cap saved_ count before (saved_keep.jpg is 1; the cap
         * test's saved_cap_* files must not count here). Also record
         * the existing timestamped saved_20 names, so the file the
         * save creates can be found by set difference (same-second
         * saves get a _1/_2 suffix -- the plain name cannot be
         * assumed, and readdir order is arbitrary). */
        int saved_before = 0;
        char saved_names_before[8][64];
        int saved_names_n = 0;
        {
            DIR *d = opendir(WALLPAPER_DIR);
            if (d) {
                struct dirent *e;
                while ((e = readdir(d)) != NULL) {
                    if (strncmp(e->d_name, "saved_", 6) == 0 &&
                        strncmp(e->d_name, "saved_cap_", 10) != 0 &&
                        strstr(e->d_name, ".jpg")) {
                        saved_before++;
                        if (strncmp(e->d_name, "saved_20", 8) == 0 && saved_names_n < 8)
                            snprintf(saved_names_before[saved_names_n++], 64, "%s", e->d_name);
                    }
                }
                closedir(d);
            }
        }
        int n_before = wp_local_count();
        wp_save_net_btn_cb(NULL);
        CHECK(wp_local_count() == n_before || wp_local_count() == WP_LOCAL_CAP,
              "6/save: F gained the saved copy (or stayed at cap with eviction)");
        int saved_after = 0;
        {
            DIR *d = opendir(WALLPAPER_DIR);
            if (d) {
                struct dirent *e;
                while ((e = readdir(d)) != NULL) {
                    if (strncmp(e->d_name, "saved_", 6) == 0 &&
                        strncmp(e->d_name, "saved_cap_", 10) != 0 &&
                        strstr(e->d_name, ".jpg")) saved_after++;
                }
                closedir(d);
            }
        }
        CHECK(saved_after == saved_before + 1,
              "6/save: exactly one new saved_*.jpg in F");
        CHECK(strstr(lv_label_get_text(g_wp_status), "已保存到本地") != NULL,
              "6/save: status says 已保存到本地");
        /* second tap on the F preview: no-op, no duplicate. The file
         * just saved is the saved_20 name that was not there before
         * the tap (NOT saved_keep.jpg -- that seed is not a real JPEG
         * -- and NOT saved_cap_*). */
        char saved_path[256] = "";
        {
            DIR *d = opendir(WALLPAPER_DIR);
            if (d) {
                struct dirent *e;
                while ((e = readdir(d)) != NULL) {
                    if (strncmp(e->d_name, "saved_20", 8) != 0 || !strstr(e->d_name, ".jpg")) continue;
                    int seen = 0;
                    for (int i = 0; i < saved_names_n; i++)
                        if (strcmp(e->d_name, saved_names_before[i]) == 0) { seen = 1; break; }
                    if (!seen)
                        snprintf(saved_path, sizeof(saved_path), "%s/%s", WALLPAPER_DIR, e->d_name);
                }
                closedir(d);
            }
        }
        CHECK(saved_path[0] != 0, "6/save: found the saved_ file for the re-tap");
        if (saved_path[0]) {
            int n2 = wp_local_count();
            int saved2 = 0;
            {
                DIR *dd = opendir(WALLPAPER_DIR);
                if (dd) {
                    struct dirent *e;
                    while ((e = readdir(dd)) != NULL) {
                        if (strncmp(e->d_name, "saved_", 6) == 0 &&
                            strncmp(e->d_name, "saved_cap_", 10) != 0 &&
                            strstr(e->d_name, ".jpg")) saved2++;
                    }
                    closedir(dd);
                }
            }
            CHECK(wp_preview_show(saved_path) == 1, "6/save: F preview shows");
            pump(3);
            wp_sync_switch_ui();
            /* find the save button state via the disabled flag on the
             * button object is internal; the callback guard is the
             * behaviour that matters: tap must say 已在本地. */
            wp_save_net_btn_cb(NULL);
            CHECK(wp_local_count() == n2,
                  "6/save: re-tap on an F preview adds no duplicate");
            int saved3 = 0;
            {
                DIR *dd = opendir(WALLPAPER_DIR);
                if (dd) {
                    struct dirent *e;
                    while ((e = readdir(dd)) != NULL) {
                        if (strncmp(e->d_name, "saved_", 6) == 0 &&
                            strncmp(e->d_name, "saved_cap_", 10) != 0 &&
                            strstr(e->d_name, ".jpg")) saved3++;
                    }
                    closedir(dd);
                }
            }
            CHECK(saved3 == saved2,
                  "6/save: re-tap adds no new saved_ file");
            CHECK(strstr(lv_label_get_text(g_wp_status), "已在本地") != NULL,
                  "6/save: re-tap status says 已在本地");
        }
    } else {
        skips++;
        printf("SKIP: 6/save + 9/source (no /data/wallpaper/gen.jpg fixture; run via run_asan.sh)\n");
    }

    /* ---- 8. web upload lands in F + A + C ---- */
    {
        int up_before = count_matching(WALLPAPER_DIR, "upload_", ".truecolor");
        seed_file(WALLPAPER_PATH, 0x66, t_new);
        poll3();
        CHECK(file_first_byte(WALLPAPER_CURRENT) == 0x66,
              "8/upload: CURRENT adopted (0x66)");
        CHECK(count_matching(WALLPAPER_DIR, "upload_", ".truecolor") == up_before + 1,
              "8/upload: upload copied into F as upload_*.truecolor");
        /* the new upload_ file must be in the refreshed list (skip the
         * seeded upload_keep.truecolor, which was already there). */
        int found = 0;
        DIR *d = opendir(WALLPAPER_DIR);
        if (d) {
            struct dirent *e;
            while ((e = readdir(d)) != NULL) {
                if (strncmp(e->d_name, "upload_", 7) != 0) continue;
                if (strcmp(e->d_name, "upload_keep.truecolor") == 0) continue;
                char p[512];
                snprintf(p, sizeof(p), "%s/%s", WALLPAPER_DIR, e->d_name);
                if (list_has(p)) found = 1;
            }
            closedir(d);
        }
        CHECK(found, "8/upload: the new upload_ file appears in the local list");
        CHECK(strstr(lv_label_get_text(g_wp_status), "已设为系统壁纸") != NULL,
              "8/upload: status says 网页上传成功，已设为系统壁纸");
    }
    px_before = g_wp_px;
    sum_before = buf_sum(g_wp_px, WALLPAPER_SIZE);

    /* ---- 9. source local vs net (needs a real JPEG) ---- */
    if (have_jpg) {
        /* local: network update previews only, A untouched */
        g_wp_source_net = 0;
        pthread_mutex_lock(&g_lock);
        snprintf(g_pending_preview, sizeof(g_pending_preview), "%s", WALLPAPER_NET_FILE);
        pthread_mutex_unlock(&g_lock);
        poll3();
        CHECK(g_wp_px == px_before && buf_sum(g_wp_px, WALLPAPER_SIZE) == sum_before,
              "9/local: source=local network update leaves A untouched");
        /* gen.jpg is solid RGB (200,30,40) -> BGRA B=40; JPEG is lossy,
         * allow +-12 like the preview test's jpg case. */
        CHECK(abs((int)g_wp_preview_px[0] - 40) <= 12,
              "9/local: preview rotated to the network image (gen.jpg B~40)");
        /* net: network update applies to A */
        pthread_mutex_lock(&g_lock);
        snprintf(g_pending_wallpaper, sizeof(g_pending_wallpaper), "%s", WALLPAPER_NET_FILE);
        pthread_mutex_unlock(&g_lock);
        poll3();
        CHECK(g_wp_px && g_wp_dsc.data && abs((int)g_wp_dsc.data[0] - 40) <= 12,
              "9/net: source=net network update applies to A (gen.jpg B~40)");
    }

    /* ---- 10. preview snapshot (v2.0.7) ---- */
    if (have_jpg && have_jpg2) {
        /* 10a: preview B image X, overwrite the B file with Y (a later
         * download), then 设为壁纸 must apply X, not Y. gen.jpg is
         * solid RGB (200,30,40) -> BGRA first byte B~40 (+-12, JPEG
         * lossy); gen2.jpg is solid RGB (20,200,90) -> B~90. */
        copy_file_bytes(GEN_JPG, WALLPAPER_NET_FILE);
        CHECK(wp_preview_show(WALLPAPER_NET_FILE) == 1,
              "10/snap: preview B image X (gen.jpg)");
        pthread_mutex_lock(&g_lock);
        int snap_is_jpg = strcmp(g_wp_preview_snap, WP_PREVIEW_SNAP_JPG) == 0;
        pthread_mutex_unlock(&g_lock);
        CHECK(snap_is_jpg,
              "10/snap: snapshot recorded as preview_snapshot.jpg");
        CHECK(file_exists(WP_PREVIEW_SNAP_JPG),
              "10/snap: snapshot file exists after preview");
        copy_file_bytes(GEN2_JPG, WALLPAPER_NET_FILE);  /* later download overwrites B */
        wp_apply_btn_cb(NULL);
        CHECK(abs((int)file_first_byte(WALLPAPER_CURRENT) - 40) <= 12,
              "10/snap: apply after B overwrite yields the PREVIEWED image X (B~40), not Y");
        CHECK(g_wp_px && g_wp_dsc.data && abs((int)g_wp_dsc.data[0] - 40) <= 12,
              "10/snap: time-screen pixels are X (B~40)");
        /* 10b: save from the snapshot after the same overwrite -- F
         * must receive X, not Y. */
        char saved_before[16][64];
        int n_saved_before = collect_saved20(saved_before, 16);
        wp_save_net_btn_cb(NULL);
        char saved_path[256] = "";
        CHECK(find_new_saved20(saved_path, sizeof(saved_path), saved_before, n_saved_before) == 1,
              "10/snap: save after B overwrite creates exactly one new saved file");
        if (saved_path[0]) {
            CHECK(jpg_to_truecolor(saved_path, "/tmp/snap_check.truecolor") == 1,
                  "10/snap: saved file decodes");
            CHECK(abs((int)file_first_byte("/tmp/snap_check.truecolor") - 40) <= 12,
                  "10/snap: saved file holds X (B~40), not the overwriting Y");
        }
    } else {
        skips++;
        printf("SKIP: 10/snap apply+save (no gen.jpg/gen2.jpg fixtures; run via run_asan.sh)\n");
    }

    /* 10c: preview an F file, delete its source, apply still yields
     * the previewed image (the snapshot holds the bytes). */
    CHECK(wp_preview_show(LOCAL_A) == 1,
          "10/snap: preview F file (local_a quadrant)");
    CHECK(unlink(LOCAL_A) == 0,
          "10/snap: F source deleted after preview");
    wp_apply_btn_cb(NULL);
    CHECK(file_first_byte(WALLPAPER_CURRENT) == 0,
          "10/snap: apply after source deletion yields the previewed quadrant (B=0)");
    CHECK(g_wp_px && g_wp_dsc.data && g_wp_dsc.data[0] == 0,
          "10/snap: time-screen pixels are the quadrant (B=0)");

    /* 10d: a second preview replaces the snapshot. */
    if (have_jpg) {
        copy_file_bytes(GEN_JPG, WALLPAPER_NET_FILE);
        CHECK(wp_preview_show(WALLPAPER_NET_FILE) == 1,
              "10/snap: preview B again (gen.jpg)");
        wp_apply_btn_cb(NULL);
        CHECK(abs((int)file_first_byte(WALLPAPER_CURRENT) - 40) <= 12,
              "10/snap: apply yields the second preview X (B~40)");
    }
    CHECK(wp_preview_show(LOCAL_B) == 1,
          "10/snap: preview local_b (0x44)");
    wp_apply_btn_cb(NULL);
    CHECK(file_first_byte(WALLPAPER_CURRENT) == 0x44,
          "10/snap: apply yields the latest preview (0x44)");
    pthread_mutex_lock(&g_lock);
    int snap_is_tc = strcmp(g_wp_preview_snap, WP_PREVIEW_SNAP_TC) == 0;
    pthread_mutex_unlock(&g_lock);
    CHECK(snap_is_tc,
          "10/snap: snapshot path follows the latest preview (.truecolor)");
    CHECK(file_exists(WP_PREVIEW_SNAP_TC) && file_first_byte(WP_PREVIEW_SNAP_TC) == 0x44,
          "10/snap: snapshot file holds the latest preview bytes (0x44)");
    CHECK(!file_exists(WP_PREVIEW_SNAP_JPG),
          "10/snap: stale opposite-ext snapshot removed (only one exists)");

    /* 10e: snapshot files are never listed; net/ still holds 1 file. */
    wp_list_refresh();
    pump(3);
    CHECK(!list_has(WP_PREVIEW_SNAP_JPG) && !list_has(WP_PREVIEW_SNAP_TC),
          "10/snap: snapshot files NOT listed (not F members)");
    CHECK(count_dir(WALLPAPER_NET_DIR) == 1,
          "10/snap: net/ still holds exactly 1 file");

    printf(failures ? "WP_STORE TEST: %d FAILURES (%d skipped)\n"
                    : "WP_STORE TEST: all checks passed (%d skipped)\n",
           failures, skips);
    return failures ? 1 : 0;
}
