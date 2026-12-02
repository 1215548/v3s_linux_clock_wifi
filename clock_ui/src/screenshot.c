/* screenshot.c -- v3s_clock_ui v1.3: 截图功能。
 * v1.9: 下滑手势已停用（误触发太多），改为右上角“截图”按钮直接保存。
 * 读 /dev/fb0（32bpp BGRA）转 P6 PPM + 24-bit BMP 存盘。只在 UI 界面用，
 * NES 游戏进行中不走这里。 */
#include "screenshot.h"
#include <linux/fb.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <sys/statvfs.h>

static char g_shot_err[128] = "";

/* v2.0.3: keep only the newest SCREENSHOT_KEEP pairs in SCREENSHOT_DIR.
 * Filenames carry the timestamp + orientation letter
 * (screenshot_YYYYMMDD_HHMMSS_h.bmp/.ppm, _v for portrait), so
 * strcmp order == chronological order. Best effort: any error just
 * leaves the old files in place, never fails the save that follows. */
void screenshot_prune_old(void)
{
    DIR *d = opendir(SCREENSHOT_DIR);
    if (!d) return;
    char names[512][64];
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL && n < 512) {
        if (strncmp(e->d_name, "screenshot_", 11) != 0) continue;
        const char *dot = strrchr(e->d_name, '.');
        if (!dot || (strcmp(dot, ".bmp") != 0 && strcmp(dot, ".ppm") != 0)) continue;
        /* real screenshot names are timestamped + lettered, 34 chars;
         * anything longer cannot be one of ours, skip it rather than
         * truncate */
        if (strlen(e->d_name) >= sizeof(names[n])) continue;
        strcpy(names[n], e->d_name);
        n++;
    }
    closedir(d);
    int keep_files = SCREENSHOT_KEEP * 2;   /* BMP + PPM per tap */
    if (n <= keep_files) return;
    /* insertion sort is fine for <= 512 short names, no qsort comparator fuss */
    for (int i = 1; i < n; i++) {
        char tmp[64];
        snprintf(tmp, sizeof(tmp), "%s", names[i]);
        int j = i - 1;
        while (j >= 0 && strcmp(names[j], tmp) > 0) { snprintf(names[j + 1], sizeof(names[j + 1]), "%s", names[j]); j--; }
        snprintf(names[j + 1], sizeof(names[j + 1]), "%s", tmp);
    }
    int deleted = 0;
    for (int i = 0; i < n - keep_files; i++) {
        char p[320];
        snprintf(p, sizeof(p), "%s/%s", SCREENSHOT_DIR, names[i]);
        if (unlink(p) == 0) deleted++;
    }
    if (deleted > 0) {
        char b[160];
        snprintf(b, sizeof(b), "[shot] pruned %d old screenshots, keeping newest %d", deleted, SCREENSHOT_KEEP);
        log_add(b);
    }
}

/* v2.0.3: one line at startup -- file count + free space, so a later
 * "UI gets slower as screenshots pile up" report can be checked
 * against the actual numbers in the same boot's serial log. */
void screenshot_startup_log(void)
{
    int n = 0;
    DIR *d = opendir(SCREENSHOT_DIR);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            if (strncmp(e->d_name, "screenshot_", 11) == 0) n++;
        }
        closedir(d);
    }
    long free_mb = -1;
    struct statvfs sv;
    if (statvfs("/data", &sv) == 0) free_mb = (long)((sv.f_bavail * (uint64_t)sv.f_bsize) / (1024 * 1024));
    char b[192];
    if (free_mb >= 0) snprintf(b, sizeof(b), "[shot] screenshots: %d files, /data free %ld MB (cap: newest %d kept)", n, free_mb, SCREENSHOT_KEEP);
    else snprintf(b, sizeof(b), "[shot] screenshots: %d files, /data free space unknown (cap: newest %d kept)", n, SCREENSHOT_KEEP);
    printf("%s\n", b);
    fflush(stdout);
    log_add(b);
}

const char *screenshot_last_error(void) { return g_shot_err; }

/* v1.5: shared fb0 capture for the PPM + BMP writers. Returns the mmap'd
 * BGRA buffer (caller must release_fb() it), or 0 with g_shot_err set. */
static int capture_fb(uint8_t **fb_out, int *w_out, int *h_out, int *fd_out, size_t *sz_out)
{
    int fd = open("/dev/fb0", O_RDONLY);
    if (fd < 0) { snprintf(g_shot_err, sizeof(g_shot_err), "打不开 /dev/fb0"); return 0; }
    struct fb_var_screeninfo vinfo;
    if (ioctl(fd, FBIOGET_VSCREENINFO, &vinfo) != 0) { snprintf(g_shot_err, sizeof(g_shot_err), "读 fb0 信息失败"); close(fd); return 0; }
    if (vinfo.bits_per_pixel != 32) { snprintf(g_shot_err, sizeof(g_shot_err), "fb0 不是 32bpp（是 %d bpp）", vinfo.bits_per_pixel); close(fd); return 0; }
    int w = vinfo.xres, h = vinfo.yres;
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096) { snprintf(g_shot_err, sizeof(g_shot_err), "fb0 尺寸异常 %dx%d", w, h); close(fd); return 0; }
    size_t fbsize = (size_t)w * h * 4;
    uint8_t *fb = mmap(NULL, fbsize, PROT_READ, MAP_SHARED, fd, 0);
    if (fb == MAP_FAILED) { snprintf(g_shot_err, sizeof(g_shot_err), "mmap fb0 失败"); close(fd); return 0; }
    *fb_out = fb; *w_out = w; *h_out = h; *fd_out = fd; *sz_out = fbsize;
    return 1;
}
static void release_fb(uint8_t *fb, size_t sz, int fd) { munmap(fb, sz); close(fd); }

static void shot_timestamp(char *ts, size_t n)
{
    time_t t = time(NULL);
    strftime(ts, n, "%Y%m%d_%H%M%S", localtime(&t));
}

/* v2.3: screenshot filename for one orientation -- the letter tells
 * the wallpaper list which way the shot was taken (a portrait shot is
 * a physical fb0 dump of a rotated screen; wp_preview_show /
 * wp_set_current transpose it back). Host-testable: pure string
 * formatting, no fb0 involved. */
void screenshot_name_for(const char *ts, int portrait, const char *ext, char *out, size_t n)
{
    snprintf(out, n, SCREENSHOT_DIR "/screenshot_%s_%c%s", ts, portrait ? 'v' : 'h', ext);
}

static int ensure_shot_dir(void)
{
    if (mkdir("/data", 0755) != 0 && errno != EEXIST) { snprintf(g_shot_err, sizeof(g_shot_err), "建 /data 失败"); return 0; }
    if (mkdir(SCREENSHOT_DIR, 0755) != 0 && errno != EEXIST) { snprintf(g_shot_err, sizeof(g_shot_err), "建 %s 失败", SCREENSHOT_DIR); return 0; }
    return 1;
}

int save_screenshot_ppm(char *out_path, size_t n)
{
    g_shot_err[0] = 0;
    if (!ensure_shot_dir()) return 0;
    screenshot_prune_old();   /* v2.0.3: cap the dir before writing */
    uint8_t *fb; int w, h, fd; size_t fbsize;
    if (!capture_fb(&fb, &w, &h, &fd, &fbsize)) return 0;

    char ts[32]; shot_timestamp(ts, sizeof(ts));
    screenshot_name_for(ts, g_orient_portrait, ".ppm", out_path, n);
    FILE *f = fopen(out_path, "wb");
    if (!f) { snprintf(g_shot_err, sizeof(g_shot_err), "写文件失败：%s", out_path); release_fb(fb, fbsize, fd); return 0; }
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    /* fb0 像素是小端 BGRA：byte0=B byte1=G byte2=R byte3=A，逐行转 RGB 写出 */
    uint8_t *row = malloc((size_t)w * 3);
    if (!row) { snprintf(g_shot_err, sizeof(g_shot_err), "内存不足"); fclose(f); release_fb(fb, fbsize, fd); return 0; }
    for (int y = 0; y < h; y++) {
        uint8_t *src = fb + (size_t)y * w * 4;
        for (int x = 0; x < w; x++) { row[x * 3] = src[x * 4 + 2]; row[x * 3 + 1] = src[x * 4 + 1]; row[x * 3 + 2] = src[x * 4]; }
        if (fwrite(row, 1, (size_t)w * 3, f) != (size_t)w * 3) break;
    }
    free(row);
    fclose(f);
    release_fb(fb, fbsize, fd);
    return 1;
}

/* v1.5: 24-bit BMP, Windows 自带照片查看器直接能打开（PPM 不行，见下）。
 * 同一帧也存一份 PPM（旧格式保留，Linux 下直接看）。BMP 是小端、
 * bottom-up（高为正数），每行 BGR + 补齐到 4 字节。 */
static void put_le16(uint8_t *p, uint16_t v) { p[0] = v & 0xff; p[1] = (v >> 8) & 0xff; }
static void put_le32(uint8_t *p, uint32_t v) { p[0] = v & 0xff; p[1] = (v >> 8) & 0xff; p[2] = (v >> 16) & 0xff; p[3] = (v >> 24) & 0xff; }

int save_screenshot_bmp(char *out_path, size_t n)
{
    g_shot_err[0] = 0;
    if (!ensure_shot_dir()) return 0;
    screenshot_prune_old();   /* v2.0.3: cap the dir before writing */
    uint8_t *fb; int w, h, fd; size_t fbsize;
    if (!capture_fb(&fb, &w, &h, &fd, &fbsize)) return 0;

    char ts[32]; shot_timestamp(ts, sizeof(ts));
    screenshot_name_for(ts, g_orient_portrait, ".bmp", out_path, n);
    FILE *f = fopen(out_path, "wb");
    if (!f) { snprintf(g_shot_err, sizeof(g_shot_err), "写文件失败：%s", out_path); release_fb(fb, fbsize, fd); return 0; }
    int row_bytes = ((w * 3 + 3) / 4) * 4;   /* 每行补齐到 4 字节 */
    uint32_t img_size = (uint32_t)row_bytes * (uint32_t)h;
    uint8_t hdr[54];
    memset(hdr, 0, sizeof(hdr));
    hdr[0] = 'B'; hdr[1] = 'M';
    put_le32(hdr + 2, 54 + img_size);
    put_le32(hdr + 10, 54);                  /* 像素数据偏移 */
    put_le32(hdr + 14, 40);                  /* DIB 头大小 */
    put_le32(hdr + 18, (uint32_t)w);
    put_le32(hdr + 22, (uint32_t)h);         /* 正数 = bottom-up */
    put_le16(hdr + 26, 1);                   /* planes */
    put_le16(hdr + 28, 24);                  /* 24bpp */
    put_le32(hdr + 34, img_size);
    if (fwrite(hdr, 1, sizeof(hdr), f) != sizeof(hdr)) { snprintf(g_shot_err, sizeof(g_shot_err), "写 BMP 头失败"); fclose(f); release_fb(fb, fbsize, fd); return 0; }
    uint8_t *row = calloc(1, (size_t)row_bytes);
    if (!row) { snprintf(g_shot_err, sizeof(g_shot_err), "内存不足"); fclose(f); release_fb(fb, fbsize, fd); return 0; }
    for (int y = h - 1; y >= 0; y--) {       /* bottom-up：先写最后一行 */
        uint8_t *src = fb + (size_t)y * w * 4;
        for (int x = 0; x < w; x++) { row[x * 3] = src[x * 4]; row[x * 3 + 1] = src[x * 4 + 1]; row[x * 3 + 2] = src[x * 4 + 2]; }
        if (fwrite(row, 1, (size_t)row_bytes, f) != (size_t)row_bytes) break;
    }
    free(row);
    fclose(f);
    release_fb(fb, fbsize, fd);
    return 1;
}

/* v1.9: 右上角“截图”按钮回调。直接保存 BMP+PPM（和 v1.5 一样），
 * 然后在当前屏上显示一条 2.5 秒的提示（toast），超时自动消失。
 * 注意：按钮在时间屏上时，点击会冒泡到 scr_time 的 CLICKED 处理
 * （点屏幕进菜单），所以这里先 lv_event_stop_bubbling()。 */
static void shot_toast_timer_cb(lv_timer_t *t)
{
    /* LVGL 8.3 in this tree has no lv_timer_get_user_data() -- user_data
     * is a public field of lv_timer_t. */
    lv_obj_t *label = (lv_obj_t *)t->user_data;
    if (label) lv_obj_del(label);
    lv_timer_del(t);
}
void screenshot_btn_cb(lv_event_t *e)
{
    lv_event_stop_bubbling(e);
    /* v1.5: BMP 为主（Windows 直接打开），PPM 也存一份（旧格式保留）。
     * 两次 capture_fb 时间戳可能差 1 秒，文件名时间戳可能不同 -- 正常。 */
    char bmp[256], ppm[256];
    int ok_bmp = save_screenshot_bmp(bmp, sizeof(bmp));
    int ok_ppm = save_screenshot_ppm(ppm, sizeof(ppm));
    char msg[300];
    if (ok_bmp) {
        snprintf(msg, sizeof(msg), "截图已保存：%s%s", bmp, ok_ppm ? "（+PPM）" : "");
        log_add("screenshot saved (bmp)");
    } else {
        snprintf(msg, sizeof(msg), "截图失败：%s", screenshot_last_error());
        log_add("screenshot FAILED");
    }
    lv_obj_t *scr = lv_scr_act();
    if (!scr) return;
    lv_obj_t *t = lv_label_create(scr);
    lv_label_set_text(t, msg);
    lv_obj_set_style_text_font(t, FONT_CJK, 0);
    lv_obj_set_style_text_color(t, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_bg_color(t, lv_color_hex(0x1a2733), 0);
    lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(t, 10, 0);
    lv_obj_set_style_radius(t, 6, 0);
    lv_obj_align(t, LV_ALIGN_CENTER, 0, 0);
    lv_obj_move_foreground(t);
    lv_timer_create(shot_toast_timer_cb, 2500, t);
}

