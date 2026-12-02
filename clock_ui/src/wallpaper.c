/* wallpaper.c -- moved verbatim from main_clock.c (v1.1); no behaviour change. */
#include "wallpaper.h"
#include "wifi.h"   /* v2.0.1: ap_start/stop threads deleted; mode switch is mode_sm.c */
#include <math.h>   /* v2.0.5: lround() in wp_preview_scale */
#include <ifaddrs.h>   /* v2.1: wp_ap_url reads the live wlan0 address */

lv_img_dsc_t g_wp_dsc;
uint8_t *g_wp_px = NULL;
time_t g_wp_mtime = 0;

/* v2.3: download orientation override for random_wallpaper_thread
 * (-1 = the home orientation, the default; set by the caller before
 * run_thread()). */
int g_wp_dl_orient = -1;
/* v2.3: boot warm-up done (once per boot, see wp_warm_both_start). */
int g_wp_warmed = 0;

/* v2.3: orientation of a file, from its filename letter (see
 * wallpaper.h). Returns 0 landscape, 1 portrait, -1 no letter. */
int wp_orient_of_path(const char *path)
{
    if (!path) return -1;
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    size_t len = strlen(base);
    /* strip the extension: find the last '.' */
    const char *dot = strrchr(base, '.');
    size_t stem = dot ? (size_t)(dot - base) : len;
    if (stem < 2 || base[stem - 2] != '_') return -1;
    char c = base[stem - 1];
    if (c == 'h' || c == 'H') return 0;
    if (c == 'v' || c == 'V') return 1;
    return -1;
}

void wp_current_path(int portrait, char *out, size_t n)
{
    if (!out || n == 0) return;
    snprintf(out, n, "%s", portrait ? WALLPAPER_CURRENT_V : WALLPAPER_CURRENT);
}

void wp_net_path_for(int portrait, char *out, size_t n)
{
    if (!out || n == 0) return;
    snprintf(out, n, "%s", portrait ? WALLPAPER_NET_FILE_V : WALLPAPER_NET_FILE);
}

void wp_snap_path_for(int portrait, const char *ext, char *out, size_t n)
{
    if (!out || n == 0) return;
    const char *base;
    if (portrait) {
        if (strcmp(ext, ".jpg") == 0) base = WP_PREVIEW_SNAP_JPG_V;
        else if (strcmp(ext, ".bmp") == 0) base = WP_PREVIEW_SNAP_BMP_V;
        else base = WP_PREVIEW_SNAP_TC_V;
    } else {
        if (strcmp(ext, ".jpg") == 0) base = WP_PREVIEW_SNAP_JPG;
        else if (strcmp(ext, ".bmp") == 0) base = WP_PREVIEW_SNAP_BMP;
        else base = WP_PREVIEW_SNAP_TC;
    }
    snprintf(out, n, "%s", base);
}

int wp_dl_url_for(int portrait, char *out, size_t n)
{
    if (!out || n == 0) return 0;
    snprintf(out, n, "https://picsum.photos/%s", portrait ? "480/800" : "800/480");
    return 1;
}

/* v2.3: 1 = the file may be set as wallpaper on the CURRENT screen
 * orientation (letter matches, or no letter on a landscape screen).
 * A _v file on a landscape screen (or _h on a portrait screen) is
 * refused by the 设为壁纸 button with a prompt to switch first. */
int wp_can_apply(const char *path)
{
    int por = wp_orient_of_path(path);
    if (por < 0) por = 0;   /* legacy file: 800x480, landscape */
    return por == g_orient_portrait;
}

int load_truecolor_wh(const char *path, int w, int h)
{
    if (w <= 0 || h <= 0) return 0;
    struct stat st;
    if (stat(path, &st) != 0 || st.st_size != WALLPAPER_SIZE) return 0;
    FILE *f = fopen(path, "rb"); if (!f) return 0;
    uint8_t *buf = malloc(WALLPAPER_SIZE);
    if (!buf) { fclose(f); return 0; }
    if (fread(buf, 1, WALLPAPER_SIZE, f) != WALLPAPER_SIZE) { free(buf); fclose(f); return 0; }
    fclose(f);
    free(g_wp_px); g_wp_px = buf; g_wp_mtime = st.st_mtime;
    memset(&g_wp_dsc, 0, sizeof(g_wp_dsc));
    g_wp_dsc.header.cf = LV_IMG_CF_TRUE_COLOR; g_wp_dsc.header.w = w; g_wp_dsc.header.h = h;
    g_wp_dsc.data_size = WALLPAPER_SIZE; g_wp_dsc.data = g_wp_px;
    /* v2.3: the descriptor must match the active orientation -- a
     * portrait descriptor on a landscape screen (or vice versa) means
     * a caller loaded the wrong set (the file's shape is fixed by its
     * path letter, so this can only happen on a caller bug). Log it;
     * still load (the pixels are valid, only the layout is suspect). */
    if (((w == PORTRAIT_W && h == PORTRAIT_H) != (g_orient_portrait != 0)))
        log_add("wp: descriptor/orient mismatch (check caller)");
    pthread_mutex_lock(&g_lock); snprintf(g_cur_wallpaper, sizeof(g_cur_wallpaper), "%s", path); pthread_mutex_unlock(&g_lock);
    return 1;
}

int load_truecolor(const char *path)
{
    return load_truecolor_wh(path, HOR_RES, VER_RES);
}

/* v2.3: load the CURRENT wallpaper of the active home orientation into
 * g_wp_px / g_wp_dsc and point g_time_bg at it (the img resizes to the
 * descriptor -- see lv_img_set_src). 1 = a wallpaper is showing.
 * When no CURRENT exists for the orientation, fill the screen with a
 * solid dark colour instead of showing a clipped image of the other
 * orientation (the preset files normally cover this; the solid fill is
 * the last resort). */
int wp_home_bg_apply(void)
{
    char cur[256];
    wp_current_path(g_orient_portrait, cur, sizeof(cur));
    int w = g_orient_portrait ? PORTRAIT_W : HOR_RES;
    int h = g_orient_portrait ? PORTRAIT_H : VER_RES;
    if (load_truecolor_wh(cur, w, h)) {
        if (g_time_bg) {
            lv_obj_set_size(g_time_bg, w, h);
            lv_obj_align(g_time_bg, LV_ALIGN_TOP_LEFT, 0, 0);
            lv_img_set_src(g_time_bg, &g_wp_dsc);
        }
        return 1;
    }
    /* last resort: solid dark background, same descriptor shape as the
     * orientation needs, so the home layout never sees a stale size. */
    uint8_t *buf = malloc(WALLPAPER_SIZE);
    if (!buf) return 0;
    for (size_t i = 0; i < WALLPAPER_SIZE; i += 4) {
        buf[i] = 0x33; buf[i + 1] = 0x27; buf[i + 2] = 0x1a; buf[i + 3] = 0xff;
    }
    free(g_wp_px); g_wp_px = buf; g_wp_mtime = 0;
    memset(&g_wp_dsc, 0, sizeof(g_wp_dsc));
    g_wp_dsc.header.cf = LV_IMG_CF_TRUE_COLOR; g_wp_dsc.header.w = w; g_wp_dsc.header.h = h;
    g_wp_dsc.data_size = WALLPAPER_SIZE; g_wp_dsc.data = g_wp_px;
    pthread_mutex_lock(&g_lock); snprintf(g_cur_wallpaper, sizeof(g_cur_wallpaper), "%s", cur); pthread_mutex_unlock(&g_lock);
    if (g_time_bg) {
        lv_obj_set_size(g_time_bg, w, h);
        lv_obj_align(g_time_bg, LV_ALIGN_TOP_LEFT, 0, 0);
        lv_img_set_src(g_time_bg, &g_wp_dsc);
    }
    log_add("wp: no wallpaper for this orientation, solid background");
    return 1;
}

/* v2.3: make sure a CURRENT file exists for the orientation, in order:
 * CURRENT itself -> B cache decoded into CURRENT -> preset jpg decoded
 * into CURRENT. 1 = CURRENT now exists (wp_home_bg_apply can load it). */
int wp_orient_ensure_current(int portrait)
{
    char cur[256];
    wp_current_path(portrait, cur, sizeof(cur));
    if (file_exists(cur)) return 1;
    char b[256];
    wp_net_path_for(portrait, b, sizeof(b));
    if (file_exists(b) && wp_set_current(b)) return 1;
    const char *pre = portrait ? WP_PRESET_V : WP_PRESET_H;
    if (file_exists(pre) && wp_set_current(pre)) return 1;
    return 0;
}

/* v2.0.5: the preview's own pixels + descriptor (see wallpaper.h).
 * Sized for the whole 360x190 box; the scaled image is packed tightly
 * from the start of the buffer (stride = scaled width, NOT the box
 * width -- the descriptor is read as a packed w x h image). */
uint8_t g_wp_preview_px[WP_PREVIEW_BOX_W * WP_PREVIEW_BOX_H * 4];
lv_img_dsc_t g_wp_preview_dsc;

static int has_ext(const char *path, const char *ext);  /* defined below, used by wp_preview_show */
static int wp_copy_file(const char *src, const char *dst); /* defined below, used by wp_preview_show */


/* v2.0.5: load a .truecolor file into a caller-supplied buffer.
 * Unlike load_truecolor() above, this never touches g_wp_px / g_wp_dsc
 * -- the preview path must not clobber the time screen's pixels. */
int load_truecolor_into(const char *path, uint8_t *buf, size_t buf_size)
{
    if (!path || !buf || buf_size < WALLPAPER_SIZE) return 0;
    struct stat st;
    if (stat(path, &st) != 0 || st.st_size != WALLPAPER_SIZE) return 0;
    FILE *f = fopen(path, "rb"); if (!f) return 0;
    int ok = fread(buf, 1, WALLPAPER_SIZE, f) == WALLPAPER_SIZE;
    fclose(f);
    return ok;
}

/* v2.0.5: scale a BGRA source image into the preview buffer.
 * Aspect-fit, never upscale: scale = min(1, 360/src_w, 190/src_h).
 * Standard 800x480 -> 317x190 (scale 190/480, lround gives 317).
 * Resampling is area-average (box filter): each output pixel averages
 * the source pixels in its footprint -- at a 2.5x downscale this is
 * visibly cleaner than nearest-neighbour (less shimmer / aliasing),
 * and still trivial work (317x190 outputs, ~6 source px each).
 * The scaled image is packed tightly at the start of g_wp_preview_px
 * (stride = out_w); g_wp_preview_dsc is set to the actual scaled size.
 * No lv_img_set_zoom anywhere: zoom would re-sample the 800x480 source
 * on every redraw (software renderer, nearest-neighbour, per-frame CPU
 * on this slow board -- v2.0.3 already measured redraw cost here) and
 * needs fiddly pivot/centering math. Pre-scaling runs once per preview
 * change; afterwards the preview is a plain 1:1 image for LVGL. */
int wp_preview_scale_box(const uint8_t *src, int src_w, int src_h, int box_w, int box_h, int *out_w, int *out_h)
{
    if (!src || src_w <= 0 || src_h <= 0) return 0;
    if (box_w <= 0 || box_h <= 0) return 0;
    /* The preview buffer is sized for the landscape box (360x190);
     * a portrait fit (114x190) is smaller, so it always fits. */
    if (box_w > WP_PREVIEW_BOX_W) box_w = WP_PREVIEW_BOX_W;
    if (box_h > WP_PREVIEW_BOX_H) box_h = WP_PREVIEW_BOX_H;
    double s = 1.0;
    double sx = (double)box_w / src_w;
    double sy = (double)box_h / src_h;
    if (sx < s) s = sx;
    if (sy < s) s = sy;
    int ow = (int)lround(src_w * s);
    int oh = (int)lround(src_h * s);
    if (ow < 1) ow = 1;
    if (oh < 1) oh = 1;
    if (ow > box_w) ow = box_w;
    if (oh > box_h) oh = box_h;
    for (int dy = 0; dy < oh; dy++) {
        int sy0 = dy * src_h / oh, sy1 = (dy + 1) * src_h / oh;
        if (sy1 <= sy0) sy1 = sy0 + 1;
        if (sy1 > src_h) sy1 = src_h;
        for (int dx = 0; dx < ow; dx++) {
            int sx0 = dx * src_w / ow, sx1 = (dx + 1) * src_w / ow;
            if (sx1 <= sx0) sx1 = sx0 + 1;
            if (sx1 > src_w) sx1 = src_w;
            uint32_t sum[4] = {0, 0, 0, 0};
            int n = 0;
            for (int y = sy0; y < sy1; y++)
                for (int x = sx0; x < sx1; x++) {
                    const uint8_t *p = src + ((size_t)y * src_w + x) * 4;
                    sum[0] += p[0]; sum[1] += p[1]; sum[2] += p[2]; sum[3] += p[3];
                    n++;
                }
            uint8_t *d = g_wp_preview_px + ((size_t)dy * ow + dx) * 4;
            d[0] = (uint8_t)(sum[0] / n); d[1] = (uint8_t)(sum[1] / n);
            d[2] = (uint8_t)(sum[2] / n); d[3] = (uint8_t)(sum[3] / n);
        }
    }
    memset(&g_wp_preview_dsc, 0, sizeof(g_wp_preview_dsc));
    g_wp_preview_dsc.header.cf = LV_IMG_CF_TRUE_COLOR;
    g_wp_preview_dsc.header.w = ow; g_wp_preview_dsc.header.h = oh;
    g_wp_preview_dsc.data_size = (size_t)ow * oh * 4;
    g_wp_preview_dsc.data = g_wp_preview_px;
    if (out_w) *out_w = ow;
    if (out_h) *out_h = oh;
    return 1;
}

/* Landscape-box wrapper (kept for the old callers / tests). */
int wp_preview_scale(const uint8_t *src, int src_w, int src_h, int *out_w, int *out_h)
{
    return wp_preview_scale_box(src, src_w, src_h, WP_PREVIEW_BOX_W, WP_PREVIEW_BOX_H, out_w, out_h);
}

/* v2.0.5: single preview entry -- show path scaled in g_wp_preview.
 * .jpg/.jpeg are decoded with the existing jpg_to_truecolor() into the
 * scratch file WALLPAPER_DIR/preview_tmp.truecolor first (same file the
 * old list-tap code used); .truecolor files load directly. Pixels go
 * through a transient 1.5MB scratch buffer into the preview buffer --
 * g_wp_px / g_wp_dsc are never touched (fixes the v2.0.4 latent bug:
 * previewing a local file used to free(g_wp_px) and load the preview
 * into it). The img object is sized to the scaled image and centered
 * in the 360x190 box (margins show the screen background -- no
 * letterbox fill).
 * v2.0.7 SNAPSHOT RULE: the source is FIRST copied verbatim to the
 * staging file WP_PREVIEW_SNAP_TMP, decoded/scaled FROM the staging
 * file, and only on success is the staging file renamed onto the
 * snapshot (WP_PREVIEW_SNAP_JPG / _BMP / _TC, same ext as the source).
 * That ordering matters twice: (a) the decode reads the staging copy,
 * so a concurrent download overwriting the B file mid-preview cannot
 * mix old and new pixels; (b) a failed preview unlinks the staging
 * file and leaves the previous snapshot intact, so g_wp_preview_snap
 * always matches what the preview img actually shows. "设为壁纸" and
 * "保存网络壁纸" MUST use g_wp_preview_snap, never g_wp_preview_path
 * (ui_wp.c does) -- what the preview shows is exactly what gets
 * applied/saved, even if the B file is overwritten by a later download
 * before the user taps the button (the v2.0.6 known edge, fixed here,
 * not by the ring). Records the ORIGINAL path in g_wp_preview_path
 * (display + the B/F test) and the snapshot path in g_wp_preview_snap.
 * v2.1: .bmp sources (screenshots) decode via bmp_to_truecolor and
 * snapshot to WP_PREVIEW_SNAP_BMP, so 设为壁纸 can apply them.
 * UI thread only (touches LVGL objects). */
/* v2.3: orientation-aware. The preview box follows the file's
 * letter: _v -> tall box (114x190), _h / no letter -> wide box
 * (360x190). Decoders run at the target shape (480x800 vs 800x480);
 * a portrait BMP screenshot is transposed back from the physical
 * fb0 dump (see bmp_to_truecolor_wh). Snapshots are per-orientation:
 * previewing a _v file writes preview_snapshot_v.*, and only the
 * same-orientation opposite-ext snapshots are dropped (the other
 * orientation's snapshot stays valid for its own preview). */
int wp_preview_show(const char *path)
{
    if (!path || !path[0] || !file_exists(path)) return 0;
    int port = wp_orient_of_path(path) == 1;
    int tw = port ? PORTRAIT_W : HOR_RES;
    int th = port ? PORTRAIT_H : VER_RES;
    int box_w = port ? WP_PREVIEW_BOX_W_V : WP_PREVIEW_BOX_W;
    int box_h = port ? WP_PREVIEW_BOX_H_V : WP_PREVIEW_BOX_H;
    int box_x = port ? WP_PREVIEW_BOX_X_V : WP_PREVIEW_BOX_X;
    int box_y = port ? WP_PREVIEW_BOX_Y_V : WP_PREVIEW_BOX_Y;
    int is_jpg = has_ext(path, ".jpg") || has_ext(path, ".jpeg");
    int is_bmp = has_ext(path, ".bmp");   /* v2.1: screenshots */
    char snap[256];
    wp_snap_path_for(port, is_jpg ? ".jpg" : (is_bmp ? ".bmp" : ".truecolor"), snap, sizeof(snap));
    /* Copy source -> staging FIRST (same ext preserved in the snapshot
     * name, so apply/save keep the right format: jpg stays jpg). Skip
     * the copy if the caller already passed the snapshot itself. */
    if (strcmp(path, snap) != 0 && strcmp(path, WP_PREVIEW_SNAP_TMP) != 0) {
        if (!wp_copy_file(path, WP_PREVIEW_SNAP_TMP)) return 0;
    }
    const char *src_path = WP_PREVIEW_SNAP_TMP;
    if (strcmp(path, snap) == 0) src_path = snap;   /* already the snapshot: decode it in place */
    char show_path[256];
    snprintf(show_path, sizeof(show_path), "%s", src_path);
    if (is_jpg) {
        if (!jpg_to_truecolor_wh(src_path, WALLPAPER_DIR "/preview_tmp.truecolor", tw, th)) {
            unlink(WP_PREVIEW_SNAP_TMP);
            return 0;
        }
        snprintf(show_path, sizeof(show_path), "%s", WALLPAPER_DIR "/preview_tmp.truecolor");
    } else if (is_bmp) {   /* v2.1: screenshots */
        if (!bmp_to_truecolor_wh(src_path, WALLPAPER_DIR "/preview_tmp.truecolor", tw, th, port)) {
            unlink(WP_PREVIEW_SNAP_TMP);
            return 0;
        }
        snprintf(show_path, sizeof(show_path), "%s", WALLPAPER_DIR "/preview_tmp.truecolor");
    } else if (!has_ext(path, ".truecolor")) {
        unlink(WP_PREVIEW_SNAP_TMP);
        return 0;
    }
    uint8_t *src = malloc(WALLPAPER_SIZE);
    if (!src) { unlink(WP_PREVIEW_SNAP_TMP); return 0; }
    int ow = 0, oh = 0;
    int ok = load_truecolor_into(show_path, src, WALLPAPER_SIZE);
    /* v2.3: the source shape comes from the path letter, not from
     * HOR_RES/VER_RES -- a portrait .truecolor is 480x800. */
    if (ok) ok = wp_preview_scale_box(src, tw, th, box_w, box_h, &ow, &oh);
    free(src);
    if (!ok) { unlink(WP_PREVIEW_SNAP_TMP); return 0; }
    /* Success only now: commit the staging file as the snapshot, so
     * the snapshot file always holds exactly the previewed image.
     * Drop the stale same-orientation opposite-ext snapshots so only
     * one exists per orientation. */
    if (strcmp(path, snap) != 0) {
        char sj[256], st[256], sb[256];
        wp_snap_path_for(port, ".jpg", sj, sizeof(sj));
        wp_snap_path_for(port, ".truecolor", st, sizeof(st));
        wp_snap_path_for(port, ".bmp", sb, sizeof(sb));
        if (!is_jpg) unlink(sj);
        if (!is_bmp) unlink(sb);
        if (is_jpg || is_bmp) unlink(st);
        if (rename(WP_PREVIEW_SNAP_TMP, snap) != 0) {
            unlink(WP_PREVIEW_SNAP_TMP);
            return 0;
        }
    }
    if (g_wp_preview) {
        /* set_src first: it reads the descriptor header (w/h) into the
         * img widget; then size + center explicitly -- do not rely on
         * the widget's self-size refresh. Centered in the
         * orientation's box (tall for _v, wide for _h). */
        lv_img_set_src(g_wp_preview, &g_wp_preview_dsc);
        lv_obj_set_size(g_wp_preview, ow, oh);
        lv_obj_align(g_wp_preview, LV_ALIGN_TOP_LEFT,
                     box_x + (box_w - ow) / 2,
                     box_y + (box_h - oh) / 2);
    }
    pthread_mutex_lock(&g_lock);
    snprintf(g_wp_preview_path, sizeof(g_wp_preview_path), "%s", path);
    snprintf(g_wp_preview_snap, sizeof(g_wp_preview_snap), "%s", snap);
    pthread_mutex_unlock(&g_lock);
    return 1;
}

/* v2.3: dimension-aware BMP loader. transpose=1 inverts the LVGL
 * ROT_90 display mapping -- a portrait screenshot is a physical
 * 800x480 fb0 dump of a rotated logical screen, so the output
 * logical pixel (x,y) samples the source at
 *   sx = y * sw / th,  sy = (tw-1-x) * ah / tw
 * (physical (px,py) = (ly, 479-lx); see the ROT_90 derivation in
 * common.h). transpose=0 is the plain aspect scale. */
int bmp_to_truecolor_wh(const char *bmp, const char *out, int w, int h, int transpose)
{
    if (w <= 0 || h <= 0) return 0;
    FILE *f = fopen(bmp, "rb");
    if (!f) return 0;
    uint8_t hdr[54];
    if (fread(hdr, 1, sizeof hdr, f) != sizeof hdr) { fclose(f); return 0; }
    if (hdr[0] != 'B' || hdr[1] != 'M') { fclose(f); return 0; }
    uint32_t off = 0, info = 0, comp = 0;
    int32_t sw = 0, sh = 0;
    uint16_t planes = 0, bpp = 0;
    memcpy(&off, hdr + 10, 4);
    memcpy(&info, hdr + 14, 4);
    memcpy(&sw, hdr + 18, 4);
    memcpy(&sh, hdr + 22, 4);
    memcpy(&planes, hdr + 26, 2);
    memcpy(&bpp, hdr + 28, 2);
    memcpy(&comp, hdr + 30, 4);
    if (info < 40 || off < 54 || sw <= 0 || sw > 4096 || sh == 0 ||
        sh > 4096 || sh < -4096 || planes != 1 || bpp != 24 || comp != 0) {
        fclose(f); return 0;
    }
    int ah = sh < 0 ? -sh : sh;   /* absolute height */
    int top_down = sh < 0;
    size_t stride = ((size_t)sw * 3 + 3) & ~(size_t)3;   /* rows pad to 4 bytes */
    uint8_t *rgb = malloc(stride * (size_t)ah);
    if (!rgb) { fclose(f); return 0; }
    if (fseek(f, (long)off, SEEK_SET) != 0 ||
        fread(rgb, 1, stride * (size_t)ah, f) != stride * (size_t)ah) {
        free(rgb); fclose(f); return 0;
    }
    fclose(f);
    uint8_t *dst = malloc(WALLPAPER_SIZE);
    if (!dst) { free(rgb); return 0; }
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        int sx, sy;
        if (transpose) {
            sx = y * sw / h;
            sy = (w - 1 - x) * ah / w;
        } else {
            sx = x * sw / w; sy = y * ah / h;
        }
        int row = top_down ? sy : (ah - 1 - sy);
        uint8_t *p = rgb + (size_t)row * stride + (size_t)sx * 3;
        uint8_t *d = dst + ((size_t)y * w + x) * 4;
        d[0] = p[0]; d[1] = p[1]; d[2] = p[2]; d[3] = 0xff; /* B,G,R,A */
    }
    free(rgb);
    FILE *o = fopen(out, "wb");
    if (!o) { free(dst); return 0; }
    size_t wr = fwrite(dst, 1, WALLPAPER_SIZE, o);
    fclose(o); free(dst);
    return wr == WALLPAPER_SIZE;
}

/* v2.1: 24-bit uncompressed BMP -> TRUE_COLOR (800x480 BGRA). Used for
 * screenshots (save_screenshot_bmp writes 24-bit BMP, 800x480) so they
 * can be previewed / applied from the wallpaper list. Any source size
 * is scaled with nearest-neighbour sampling, like the jpg/ppm
 * converters. Bottom-up (positive height, the usual file) and top-down
 * (negative height) both work. Returns 1 on success (exactly
 * WALLPAPER_SIZE bytes written). Landscape wrapper of the _wh loader. */
int bmp_to_truecolor(const char *bmp, const char *out)
{
    return bmp_to_truecolor_wh(bmp, out, HOR_RES, VER_RES, 0);
}

/* v2.3: dimension-aware PPM loader (plain scale; PPM screenshots
 * are not previewed/applied -- only BMP is -- so no transpose). */
int ppm_to_truecolor_wh(const char *ppm, const char *out, int w, int h)
{
    if (w <= 0 || h <= 0) return 0;
    FILE *f = fopen(ppm, "rb"); if (!f) return 0;
    char magic[3] = {0}; if (fscanf(f, "%2s", magic) != 1 || strcmp(magic, "P6")) { fclose(f); return 0; }
    int sw = 0, sh = 0, maxv = 0, c;
    /* 跳过注释 */
    do { c = fgetc(f); } while (c == '#');
    if (c != EOF) ungetc(c, f);
    if (fscanf(f, "%d %d %d", &sw, &sh, &maxv) != 3 || sw <= 0 || sh <= 0 || maxv != 255) { fclose(f); return 0; }
    fgetc(f); /* 单个空白 */
    uint8_t *rgb = malloc((size_t)sw * sh * 3);
    if (!rgb) { fclose(f); return 0; }
    if (fread(rgb, 1, (size_t)sw * sh * 3, f) != (size_t)sw * sh * 3) { free(rgb); fclose(f); return 0; }
    fclose(f);
    FILE *o = fopen(out, "wb"); if (!o) { free(rgb); return 0; }
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        int sx = x * sw / w, sy = y * sh / h;
        uint8_t *p = rgb + ((size_t)sy * sw + sx) * 3;
        uint8_t bgra[4] = {p[2], p[1], p[0], 0xff};
        fwrite(bgra, 1, 4, o);
    }
    fclose(o); free(rgb);
    return 1;
}

int ppm_to_truecolor(const char *ppm, const char *out)
{
    return ppm_to_truecolor_wh(ppm, out, HOR_RES, VER_RES);
}
/* v1.8: JPEG -> TRUE_COLOR via stb_image (public domain, single header,
 * src/stb/stb_image.h). Chosen over ChaN tjpgd because tjpgd decodes
 * baseline JPEG only -- but picsum serves PROGRESSIVE JPEG (verified
 * 2026-11-30: `file` reports "progressive" on real picsum downloads,
 * tjpgd returned JDR_FMT3 on both test files). stb_image handles baseline
 * AND progressive JPEG (12 bpc / arithmetic not supported, same as IJG).
 * Decodes to RGB888, scales any source size to 800x480 with
 * nearest-neighbour sampling, writes the 1,536,000-byte TRUE_COLOR file.
 * Runs in the worker thread like ppm_to_truecolor(); it only writes a
 * file, never touches LVGL state, so the UI thread still loads the
 * result via g_pending_wallpaper -> load_truecolor(). */
#define STB_IMAGE_IMPLEMENTATION
#include "stb/stb_image.h"

/* v2.3: dimension-aware JPEG loader (plain scale -- a portrait
 * picsum JPEG is natively 480x800, so no transpose is needed). */
int jpg_to_truecolor_wh(const char *jpg, const char *out, int w, int h)
{
    if (w <= 0 || h <= 0) return 0;
    int sw = 0, sh = 0, n = 0;
    uint8_t *rgb = stbi_load(jpg, &sw, &sh, &n, 3);
    if (!rgb || sw <= 0 || sh <= 0 || sw > 4096 || sh > 4096) {
        if (rgb) stbi_image_free(rgb);
        return 0;
    }
    uint8_t *dst = malloc(WALLPAPER_SIZE);
    if (!dst) { stbi_image_free(rgb); return 0; }
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        int sx = x * sw / w, sy = y * sh / h;
        uint8_t *p = rgb + ((size_t)sy * sw + sx) * 3;
        uint8_t *d = dst + ((size_t)y * w + x) * 4;
        d[0] = p[2]; d[1] = p[1]; d[2] = p[0]; d[3] = 0xff; /* B,G,R,A */
    }
    stbi_image_free(rgb);
    FILE *o = fopen(out, "wb");
    if (!o) { free(dst); return 0; }
    size_t wr = fwrite(dst, 1, WALLPAPER_SIZE, o);
    fclose(o); free(dst);
    return wr == WALLPAPER_SIZE;
}

int jpg_to_truecolor(const char *jpg, const char *out)
{
    return jpg_to_truecolor_wh(jpg, out, HOR_RES, VER_RES);
}

/* v1.9: wallpaper persistence. The time screen shows WALLPAPER_CURRENT
 * and nothing else. "设为壁纸" and network auto-update both funnel
 * through wp_set_current(); the web-upload server still writes
 * WALLPAPER_PATH, and ui_poll_cb adopts a *new* upload by copying it to
 * CURRENT -- so a fresh upload still shows up, but merely returning home
 * can no longer revert a wallpaper the user already set (the v1.9 bug:
 * the time screen compared WALLPAPER_PATH's mtime against the mtime of
 * whatever file was last loaded, which was almost never WALLPAPER_PATH). */
static int wp_copy_file(const char *src, const char *dst)
{
    FILE *f = fopen(src, "rb"); if (!f) return 0;
    FILE *o = fopen(dst, "wb"); if (!o) { fclose(f); return 0; }
    uint8_t buf[8192]; size_t n; int ok = 1;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) {
        if (fwrite(buf, 1, n, o) != n) { ok = 0; break; }
    }
    if (fclose(o) != 0) ok = 0;
    fclose(f);
    return ok;
}

static int has_ext(const char *path, const char *ext)
{
    size_t pl = strlen(path), el = strlen(ext);
    if (pl < el) return 0;
    return strcasecmp(path + pl - el, ext) == 0;
}

/* v2.3: orientation-aware. The target CURRENT comes from the source
 * file's letter (_v -> current_v.truecolor, _h / no letter ->
 * current_h.truecolor); decoders run at that shape, and a portrait
 * BMP screenshot is transposed back from the physical fb0 dump.
 * The home background (g_wp_px / g_wp_dsc) is loaded ONLY when the
 * file's orientation matches the active home orientation -- writing
 * the _v CURRENT while the home screen is landscape must not clobber
 * the landscape pixels (e.g. wp_orient_ensure_current warming the
 * other set). Returns 1 when the CURRENT file was written, whether
 * or not the background was reloaded. Callers that point g_time_bg
 * at the descriptor must check the orientation themselves (see
 * ui_poll_cb's g_pending_wallpaper handling). */
int wp_set_current(const char *path)
{
    if (!path || !path[0] || !file_exists(path)) return 0;
    int port = wp_orient_of_path(path) == 1;
    int tw = port ? PORTRAIT_W : HOR_RES;
    int th = port ? PORTRAIT_H : VER_RES;
    char cur[256];
    wp_current_path(port, cur, sizeof(cur));
    int ok;
    if (has_ext(path, ".jpg") || has_ext(path, ".jpeg"))
        ok = jpg_to_truecolor_wh(path, cur, tw, th);
    else if (has_ext(path, ".bmp"))   /* v2.1: screenshots */
        ok = bmp_to_truecolor_wh(path, cur, tw, th, port);
    else if (has_ext(path, ".truecolor"))
        ok = wp_copy_file(path, cur);
    else
        return 0;
    if (!ok) return 0;
    if (port == g_orient_portrait) {
        /* Matching orientation: load the pixels AND point the home
         * img at them (the img resizes to the descriptor) -- callers
         * no longer need their own lv_img_set_src after this call. */
        if (!load_truecolor_wh(cur, tw, th)) return 0;
        if (g_time_bg) lv_img_set_src(g_time_bg, &g_wp_dsc);
    }
    return 1;
}

/* v2.0.6: A/B/C/F stores. The four "arrays" live ON DISK as files +
 * a filename list; only A (g_wp_px, 1.5MB) and C (the preview buffer,
 * 273KB) hold pixels in RAM. This ends the v2.0.5 behaviour where
 * every random download saved TWO timestamped files
 * (picsum_<ts>.jpg + picsum_<ts>.truecolor, ~1.53MB), never deleted --
 * ~440MB/day at the 5-minute auto-update interval, unbounded, on a
 * 14.7GB card.
 *   A: single image, WALLPAPER_CURRENT (writer: wp_set_current only).
 *   B: ONE file, WALLPAPER_NET_FILE (net/current.jpg) -- v2.0.7: the
 *      v2.0.6 ring (net_00..09.jpg + net_idx in wp.conf) is GONE.
 *      Its older slots were unreachable from the UI, so the ring only
 *      delayed overwrites; staleness is fixed by the preview snapshot
 *      instead (see wp_preview_show). Every download overwrites this
 *      same jpg; decode happens on demand.
 *   C: single slot, the v2.0.5 preview buffer + wp_preview_show().
 *   F: the WALLPAPER_DIR library itself, cap WP_LOCAL_CAP files,
 *      oldest-first eviction with notice. Members: web uploads
 *      (upload_<ts>.truecolor) + saved network wallpapers
 *      (saved_<ts>.jpg) + legacy picsum_*.jpg (kept, under the cap).
 *      current.truecolor (A), the upload staging file
 *      wallpaper.truecolor and preview_tmp.truecolor are NOT members. */

int wp_is_net_path(const char *path)
{
    if (!path) return 0;
    size_t dl = strlen(WALLPAPER_NET_DIR);
    return strncmp(path, WALLPAPER_NET_DIR, dl) == 0 && path[dl] == '/';
}

/* F membership: a regular image file directly in WALLPAPER_DIR.
 * The net/ subdir never shows up here (readdir lists it as a
 * directory entry, and this checks for a regular file); the three
 * non-member files are excluded by name. */
int wp_is_f_member(const char *path)
{
    if (!path) return 0;
    size_t dl = strlen(WALLPAPER_DIR);
    if (strncmp(path, WALLPAPER_DIR, dl) != 0 || path[dl] != '/') return 0;
    const char *name = path + dl + 1;
    if (strchr(name, '/')) return 0;   /* not directly in the dir */
    /* v2.3: both orientations' A files + the portrait upload staging
     * are excluded (the legacy letter-less current.truecolor stays
     * excluded too -- the migration renames it away). */
    if (strcmp(name, "current.truecolor") == 0) return 0;    /* A (legacy) */
    if (strcmp(name, "current_h.truecolor") == 0) return 0;  /* A */
    if (strcmp(name, "current_v.truecolor") == 0) return 0;  /* A */
    if (strcmp(name, "wallpaper.truecolor") == 0) return 0;  /* upload staging */
    if (strcmp(name, "wallpaper_v.truecolor") == 0) return 0;/* upload staging (portrait) */
    if (strcmp(name, "preview_tmp.truecolor") == 0) return 0;/* preview scratch */
    /* v2.0.7: the preview snapshot files are not library members --
     * they are a single staging copy of whatever is previewed, not
     * images the user saved. (preview_snapshot.tmp has no image ext
     * and is excluded by the ext check below anyway.) v2.3: both
     * orientations' snapshots. */
    if (strcmp(name, "preview_snapshot.jpg") == 0) return 0;
    if (strcmp(name, "preview_snapshot.truecolor") == 0) return 0;
    if (strcmp(name, "preview_snapshot.bmp") == 0) return 0;   /* v2.1: BMP snapshot */
    if (strcmp(name, "preview_snapshot_h.jpg") == 0) return 0;
    if (strcmp(name, "preview_snapshot_h.truecolor") == 0) return 0;
    if (strcmp(name, "preview_snapshot_h.bmp") == 0) return 0;
    if (strcmp(name, "preview_snapshot_v.jpg") == 0) return 0;
    if (strcmp(name, "preview_snapshot_v.truecolor") == 0) return 0;
    if (strcmp(name, "preview_snapshot_v.bmp") == 0) return 0;
    /* v2.3: the preset wallpapers are system files, never evicted by
     * the F cap. */
    if (strcmp(name, "preset_h.jpg") == 0) return 0;
    if (strcmp(name, "preset_v.jpg") == 0) return 0;
    if (!has_ext(path, ".truecolor") && !has_ext(path, ".jpg") &&
        !has_ext(path, ".jpeg")) return 0;
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return 0;
    return 1;
}

int wp_local_count(void)
{
    DIR *d = opendir(WALLPAPER_DIR);
    if (!d) return 0;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        char p[512];
        snprintf(p, sizeof(p), "%s/%s", WALLPAPER_DIR, e->d_name);
        if (wp_is_f_member(p)) n++;
    }
    closedir(d);
    return n;
}

/* Evict the single oldest F member (by mtime, ns precision). Returns
 * 1 if a file was removed. Never touches non-members. */
static int wp_evict_oldest(void)
{
    DIR *d = opendir(WALLPAPER_DIR);
    if (!d) return 0;
    char oldest[512] = "";
    struct timespec om = {0, 0};
    int found = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        char p[512];
        snprintf(p, sizeof(p), "%s/%s", WALLPAPER_DIR, e->d_name);
        if (!wp_is_f_member(p)) continue;
        struct stat st;
        if (stat(p, &st) != 0) continue;
        if (!found || st.st_mtim.tv_sec < om.tv_sec ||
            (st.st_mtim.tv_sec == om.tv_sec && st.st_mtim.tv_nsec < om.tv_nsec)) {
            found = 1; om = st.st_mtim;
            snprintf(oldest, sizeof(oldest), "%s", p);
        }
    }
    closedir(d);
    if (!found) return 0;
    if (unlink(oldest) != 0) return 0;
    log_add("F cap: evicted oldest local file");
    return 1;
}

/* v2.3: the B path for the download in flight. g_wp_dl_orient (>= 0
 * while a download is running) wins; otherwise the current home
 * orientation. Callers that download for the OTHER orientation
 * (warm-up) set g_wp_dl_orient first. */
int wp_net_path(char *out, size_t n)
{
    if (!out || n == 0) return 0;
    run_cmd("mkdir -p " WALLPAPER_NET_DIR);
    int port = (g_wp_dl_orient >= 0) ? g_wp_dl_orient : g_orient_portrait;
    wp_net_path_for(port, out, n);
    return 1;
}

/* Timestamped F name; a same-second collision gets _1, _2 ...
 * v2.3: the letter of the source file is kept (saved_<ts>_h.jpg /
 * upload_<ts>_v.truecolor), so the library stays split by
 * orientation and the set-guard can tell them apart. */
static void wp_f_name(char *out, size_t n, int is_jpg, int portrait)
{
    char ts[32];
    time_t t = time(NULL);
    strftime(ts, sizeof(ts), "%Y%m%d_%H%M%S", localtime(&t));
    const char *letter = portrait ? "v" : "h";
    for (int k = 0; k < 100; k++) {
        if (k == 0)
            snprintf(out, n, WALLPAPER_DIR "/%s_%s_%s.%s",
                     is_jpg ? "saved" : "upload", ts, letter, is_jpg ? "jpg" : "truecolor");
        else
            snprintf(out, n, WALLPAPER_DIR "/%s_%s_%s_%d.%s",
                     is_jpg ? "saved" : "upload", ts, letter, k, is_jpg ? "jpg" : "truecolor");
        if (!file_exists(out)) return;
    }
    snprintf(out, n, WALLPAPER_DIR "/%s_%s_%s_x.%s",
             is_jpg ? "saved" : "upload", ts, letter, is_jpg ? "jpg" : "truecolor");
}

int wp_store_save_to_local(const char *src, char *out, size_t outn, int *evicted)
{
    if (evicted) *evicted = 0;
    if (!src || !src[0] || !file_exists(src)) return 0;
    int is_jpg = has_ext(src, ".jpg") || has_ext(src, ".jpeg");
    if (!is_jpg && !has_ext(src, ".truecolor")) return 0;
    run_cmd("mkdir -p " WALLPAPER_DIR);
    /* Enforce the cap BEFORE writing: evict until there is room for
     * one more file. Each eviction is logged; the caller turns the
     * flag into the status-line notice. */
    int ev = 0;
    while (wp_local_count() >= WP_LOCAL_CAP) {
        if (!wp_evict_oldest()) break;
        ev = 1;
    }
    if (evicted) *evicted = ev;
    char dst[256];
    wp_f_name(dst, sizeof(dst), is_jpg, wp_orient_of_path(src) == 1);
    if (!wp_copy_file(src, dst)) return 0;
    if (out && outn) snprintf(out, outn, "%s", dst);
    return 1;
}

/* One-time migration (build_wp, once): the v2.0.5 random-download
 * cache files picsum_*.truecolor are regenerable (their jpgs decode
 * again on demand), so delete them. Their jpgs stay as F members,
 * subject to the cap (evicted oldest-first if over). User data
 * (upload_*, saved_*, anything else) is never touched here -- it only
 * leaves via the F cap, with notice. */
/* v2.3: one-time rename of a letter-less legacy file onto its
 * landscape (_h) name. If the _h file already exists the legacy one
 * is stale -- unlink it instead. Never overwrites. */
static void wp_migrate_rename(const char *oldp, const char *newp)
{
    if (!file_exists(oldp)) return;
    if (file_exists(newp)) {
        unlink(oldp);
        log_add("cache migration: removed stale legacy file (new _h file already exists)");
        return;
    }
    if (rename(oldp, newp) == 0) {
        char b[256];
        snprintf(b, sizeof(b), "cache migration: renamed legacy file to _h name");
        log_add(b);
    }
}

void wp_migrate_stale_cache(void)
{
    static int done = 0;
    if (done) return;
    done = 1;
    /* v2.3: pre-v2.3 files had no orientation letter -- they are all
     * landscape, so they take the _h name. The CURRENT file is
     * renamed (not copied): its mtime decides the home reload, and a
     * copy would need a fresh decode to keep working. */
    wp_migrate_rename(WALLPAPER_CURRENT_LEGACY, WALLPAPER_CURRENT);
    wp_migrate_rename(WALLPAPER_NET_FILE_LEGACY, WALLPAPER_NET_FILE);
    wp_migrate_rename("/data/wallpaper/preview_snapshot.jpg", WP_PREVIEW_SNAP_JPG);
    wp_migrate_rename("/data/wallpaper/preview_snapshot.truecolor", WP_PREVIEW_SNAP_TC);
    wp_migrate_rename("/data/wallpaper/preview_snapshot.bmp", WP_PREVIEW_SNAP_BMP);
    DIR *d = opendir(WALLPAPER_DIR);
    if (!d) return;
    int removed = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (strncmp(e->d_name, "picsum_", 7) != 0) continue;
        if (!has_ext(e->d_name, ".truecolor")) continue;
        char p[512];
        snprintf(p, sizeof(p), "%s/%s", WALLPAPER_DIR, e->d_name);
        struct stat st;
        if (stat(p, &st) == 0 && S_ISREG(st.st_mode) && unlink(p) == 0) removed++;
    }
    closedir(d);
    if (removed > 0) {
        char b[128];
        snprintf(b, sizeof(b), "cache migration: removed %d stale picsum_*.truecolor", removed);
        log_add(b);
    }
    /* v2.0.7: the v2.0.6 B ring is gone -- delete leftover ring files
     * (net/net_*.jpg). The new single B file (net/current.jpg) does not
     * match the "net_" prefix and is never touched here. v2.0.6 was
     * never board-tested, so no board should have these, but be safe. */
    {
        DIR *nd = opendir(WALLPAPER_NET_DIR);
        if (nd) {
            int rremoved = 0;
            struct dirent *e;
            while ((e = readdir(nd)) != NULL) {
                if (strncmp(e->d_name, "net_", 4) != 0) continue;
                if (!has_ext(e->d_name, ".jpg") && !has_ext(e->d_name, ".jpeg")) continue;
                char p[512];
                snprintf(p, sizeof(p), "%s/%s", WALLPAPER_NET_DIR, e->d_name);
                struct stat st;
                if (stat(p, &st) == 0 && S_ISREG(st.st_mode) && unlink(p) == 0) rremoved++;
            }
            closedir(nd);
            if (rremoved > 0) {
                char b[128];
                snprintf(b, sizeof(b), "cache migration: removed %d stale B-ring net_*.jpg", rremoved);
                log_add(b);
            }
        }
    }
    /* Kept picsum_*.jpg are F members now: enforce the cap. */
    int ev = 0;
    while (wp_local_count() > WP_LOCAL_CAP) {
        if (!wp_evict_oldest()) break;
        ev = 1;
    }
    if (ev) log_add("cache migration: F over cap, evicted oldest to fit");
}

/* v2.0.4: screen-independent web-upload adoption (board 2026-12-01 01:57).
 * THE GAP in v2.0.3: the adoption check lived ONLY inside the scr_time
 * branch of ui_poll_cb, so it ran only when the time screen was showing.
 * The whole upload flow happens on scr_wp (enter AP -> phone uploads ->
 * exit AP -> switch back), and the mode switch never changes screens, so
 * the upload was never noticed until the user happened to go home -- and
 * the wallpaper screen itself gave no sign the upload had become the
 * wallpaper, so the user went to the local list and set it by hand.
 * Now wp_upload_watch_tick() runs on EVERY ui_poll_cb tick regardless of
 * screen: a new upload is adopted within ~200ms of landing, the time
 * screen AND the wallpaper preview reload, and the copy into CURRENT
 * survives the AP->station switch (file-based, no driver involved).
 * Rules (v1.9 invariant kept): CURRENT stays the only source of truth
 * for the displayed wallpaper -- adoption copies the upload into CURRENT
 * via wp_set_current(), never re-points the time screen at the upload
 * file. An upload is adopted only if its mtime is NEWER than CURRENT's
 * (an old upload must never override a wallpaper the user already set);
 * mtimes are compared at nanosecond precision (st_mtim) so a second
 * upload landing in the same second as the CURRENT copy still counts as
 * newer (1s granularity would silently drop it). One attempt per
 * distinct upload mtime: a failed attempt is logged once and not
 * retried every tick (a re-upload has a new mtime, so it gets a fresh
 * attempt). Only stat() calls run when nothing changed -- negligible. */
/* v2.3: per-orientation attempt tracking (one entry per staging). */
static struct timespec wp_last_attempted[2] = {{0, 0}, {0, 0}}; /* mtime of the last upload we tried to adopt */
static struct timespec wp_last_failed[2] = {{0, 0}, {0, 0}};    /* mtime of the last failed attempt (log once) */

/* v2.3: adopt one staging file (landscape WALLPAPER_PATH or portrait
 * WALLPAPER_PATH_V) into the CURRENT of the same orientation. The
 * staging's letter decides the target (wp_set_current routes by
 * letter); a portrait upload never touches current_h. */
static void wp_upload_adopt_one(const char *staging, const char *cur_path, int idx, int portrait)
{
    struct stat st, cst;
    if (stat(staging, &st) != 0 || st.st_size != WALLPAPER_SIZE) return;
    struct timespec m = st.st_mtim;
    if (m.tv_sec == wp_last_attempted[idx].tv_sec && m.tv_nsec == wp_last_attempted[idx].tv_nsec)
        return; /* already attempted this exact upload */
    struct timespec cur = {0, 0};  /* CURRENT missing counts as 0: adopt to establish it */
    if (stat(cur_path, &cst) == 0 && cst.st_size == WALLPAPER_SIZE) cur = cst.st_mtim;
    if (m.tv_sec < cur.tv_sec || (m.tv_sec == cur.tv_sec && m.tv_nsec <= cur.tv_nsec))
        return; /* stale upload: older than (or same as) the current wallpaper */
    wp_last_attempted[idx] = m;  /* one attempt per distinct upload */
    if (!wp_set_current(staging)) {
        if (m.tv_sec != wp_last_failed[idx].tv_sec || m.tv_nsec != wp_last_failed[idx].tv_nsec) {
            wp_last_failed[idx] = m;
            log_add("web upload adopt FAILED (upload file unreadable?)");
        }
        return;
    }
    /* v2.0.6: keep the upload in the local library (F) as a
     * timestamped copy, so it shows in the left list and survives.
     * A failed F save must not fail the adoption (the wallpaper is
     * already set); it is only logged. The F name keeps the
     * orientation letter (wp_store_save_to_local). */
    {
        char dst[256]; int ev = 0;
        if (wp_store_save_to_local(staging, dst, sizeof(dst), &ev)) {
            if (ev) log_add("web upload: F was full, evicted oldest local file");
            wp_list_refresh();
        } else {
            log_add("web upload: F save FAILED (upload adopted, not kept in local list)");
        }
    }
    /* v2.3: wp_set_current already pointed g_time_bg at the new
     * descriptor when the orientation matches (the old explicit
     * lv_img_set_src here is gone). */
    /* v2.0.5: preview the adopted upload scaled, via the single preview
     * entry -- the old code pointed the preview at &g_wp_dsc (800x480,
     * top-left crop in the 360x190 box). wp_preview_show also records
     * the staging path in g_wp_preview_path (as before). */
    wp_preview_show(staging);
    pthread_mutex_lock(&g_lock);
    snprintf(g_dl_status, sizeof(g_dl_status), "网页上传成功，已设为系统壁纸（%s）", portrait ? "竖屏" : "横屏");
    pthread_mutex_unlock(&g_lock);
    log_add("web upload adopted as current wallpaper");
}

void wp_upload_watch_tick(void)
{
    wp_upload_adopt_one(WALLPAPER_PATH, WALLPAPER_CURRENT, 0, 0);
    wp_upload_adopt_one(WALLPAPER_PATH_V, WALLPAPER_CURRENT_V, 1, 1);
}

/* v1.9: tiny config file for the wallpaper screen. */
void wp_config_load(void)
{
    FILE *f = fopen(WALLPAPER_CONF, "r");
    if (!f) return;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "source=", 7) == 0)
            g_wp_source_net = (strstr(line, "net") != NULL);
        else if (strncmp(line, "auto_min=", 9) == 0) {
            int m = atoi(line + 9);
            if (m == 0 || m == 5 || m == 15 || m == 30 || m == 60) g_wp_auto_min = m;
        }
        /* v2.0.7: "net_idx=" (v2.0.6 ring index) is no longer read -- B
         * is one file now. A stale line in an old wp.conf is ignored
         * here and disappears on the next wp_config_save(), which
         * rewrites the whole file. */
    }
    fclose(f);
}

void wp_config_save(void)
{
    FILE *f = fopen(WALLPAPER_CONF, "w");
    if (!f) return;
    fprintf(f, "source=%s\nauto_min=%d\n",
            g_wp_source_net ? "net" : "local", g_wp_auto_min);
    fclose(f);
}

/* v2.3: download ONE random wallpaper into the B cache of the given
 * orientation. The URL follows the orientation (picsum 800/480 vs
 * 480/800) and the file is that orientation's B file. Returns 1 on
 * success (a valid JPEG sits in the B file), 0 on failure (a partial
 * download is unlinked, so the B file never holds half a JPEG).
 * code_out receives the curl exit code (0 on success, -2 when
 * /usr/bin/curl is missing). No status text, no pending -- the caller
 * decides what the download means. Per-orientation temp files
 * (/tmp/curl_h.code / _v.code) so a random download and the warm-up
 * thread can never read each other's exit code. */
static int wp_download_to_b(int portrait, int *code_out)
{
    char jpg[256];
    wp_net_path_for(portrait, jpg, sizeof(jpg));
    run_cmd("mkdir -p " WALLPAPER_NET_DIR);
    /* v1.3: 板上 BusyBox wget 不支持 HTTPS（实测 `not an http or ftp url`），
     * 改调静态 curl（/usr/bin/curl + /etc/ssl/certs/cacert.pem，见 v3s_curl_static.zip）。
     * curl 缺失时不悄悄回退到 wget（HTTPS 下 wget 必败），直接报清楚。 */
    if (!file_exists("/usr/bin/curl")) {
        if (code_out) *code_out = -2;
        log_add("random wallpaper: /usr/bin/curl missing, not falling back to wget (no HTTPS)");
        return 0;
    }
    char url[64];
    wp_dl_url_for(portrait, url, sizeof(url));
    char codepath[32], errpath[32];
    snprintf(codepath, sizeof(codepath), "/tmp/curl_%c.code", portrait ? 'v' : 'h');
    snprintf(errpath, sizeof(errpath), "/tmp/curl_%c.err", portrait ? 'v' : 'h');
    char cmd[512];
    snprintf(cmd, sizeof(cmd), "curl -L --max-time 20 -o %s '%s' 2>%s; echo $? > %s", jpg, url, errpath, codepath);
    run_cmd(cmd);
    FILE *cf = fopen(codepath, "r"); int code = -1; if (cf) { if (fscanf(cf, "%d", &code) != 1) code = -1; fclose(cf); }
    struct stat st;
    if (code != 0 || stat(jpg, &st) != 0 || st.st_size < 1000) {
        unlink(jpg);   /* keep B clean: a partial download must not sit in the single B file */
        if (code_out) *code_out = code;
        log_add("random wallpaper: curl failed");
        return 0;
    }
    if (code_out) *code_out = 0;
    return 1;
}

void *random_wallpaper_thread(void *arg)
{
    (void)arg;
    /* v2.3: the download orientation is consumed here -- g_wp_dl_orient
     * (>= 0) wins, else the home orientation; it is reset to -1 so a
     * later download does not inherit a stale orientation. */
    int port;
    pthread_mutex_lock(&g_lock);
    port = (g_wp_dl_orient >= 0) ? g_wp_dl_orient : g_orient_portrait;
    g_wp_dl_orient = -1;
    pthread_mutex_unlock(&g_lock);
    int code = -1;
    if (!wp_download_to_b(port, &code)) {
        pthread_mutex_lock(&g_lock);
        if (code == -2)
            snprintf(g_dl_status, sizeof(g_dl_status), "随机壁纸不可用：板上没有 /usr/bin/curl（先装 v3s_curl_static.zip）");
        else
            snprintf(g_dl_status, sizeof(g_dl_status), "下载失败（curl 返回 %d）：检查 WiFi/DNS，或看 /tmp/curl_%c.err", code, port ? 'v' : 'h');
        pthread_mutex_unlock(&g_lock);
        pthread_mutex_lock(&g_lock); g_worker_busy = 0; pthread_mutex_unlock(&g_lock);
        return NULL;
    }
    {
        /* v1.9: two modes, apply flag unchanged. apply=1 (network
         * auto-update, source=网络): hand the B jpg to the UI
         * thread as the new wallpaper (wp_set_current decodes it into
         * CURRENT). apply=0 (manual "随机壁纸" button): preview ONLY
         * (wp_preview_show decodes it into the preview buffer) -- the
         * system wallpaper is untouched until the user taps "设为壁纸",
         * whatever the source setting is. */
        int apply;
        pthread_mutex_lock(&g_lock); apply = g_wp_random_apply; pthread_mutex_unlock(&g_lock);
        char jpg[256];
        wp_net_path_for(port, jpg, sizeof(jpg));
        const char *base = strrchr(jpg, '/');
        const char *name = base ? base + 1 : jpg;   /* "current_h.jpg" / "current_v.jpg" -- bounded, no truncation warning */
        if (apply) {
            pthread_mutex_lock(&g_lock);
            snprintf(g_dl_status, sizeof(g_dl_status), "随机壁纸已下载：%.32s", name);
            pthread_mutex_unlock(&g_lock);
            log_add("random wallpaper: downloaded to B (single file)");
            pthread_mutex_lock(&g_lock);
            snprintf(g_pending_wallpaper, sizeof(g_pending_wallpaper), "%s", jpg);
            pthread_mutex_unlock(&g_lock);
        } else {
            pthread_mutex_lock(&g_lock);
            snprintf(g_dl_status, sizeof(g_dl_status), "随机预览已就绪（点“设为壁纸”应用）：%.32s", name);
            snprintf(g_pending_preview, sizeof(g_pending_preview), "%s", jpg);
            pthread_mutex_unlock(&g_lock);
            log_add("random wallpaper: preview ready");
        }
    }
    pthread_mutex_lock(&g_lock); g_worker_busy = 0; pthread_mutex_unlock(&g_lock);
    return NULL;
}

/* v2.3: boot warm-up -- download one wallpaper per orientation into
 * the B caches, so a later orientation switch reads local files
 * instead of waiting on the network. Cache-only: no pending, no
 * status text (the user never asked for these downloads). A failed
 * orientation only logs; the switch path falls back to the preset
 * (wp_orient_ensure_current). If a random download is already running
 * (g_worker_busy), that orientation is skipped -- its B file is being
 * filled by the download in flight, and two curls must never write
 * the same B file. Runs on its own detached thread; g_wp_warmed is
 * set by wp_warm_both_start() (meaning "started"), so a second call
 * is a no-op even while this thread is still running. */
void *wp_warm_both_thread(void *arg)
{
    (void)arg;
    /* v2.5: if the clock is still unset (before 2024-01-01 -- the
     * board has no RTC and sits at 1970 after a power cycle until NTP
     * runs), wait for the NTP attempt to settle before downloading:
     * curl's HTTPS cert validation fails on a 1970 clock, so an
     * immediate download always fails (board 2026-12-01 21:19:
     * "curl failed" with WiFi up). Bounded: at most 10 s (100 ms
     * polls), then download anyway -- a failed NTP must never block
     * the warm-up forever. A sane clock skips the wait entirely. */
    if (time(NULL) < 1704067200L) {   /* 2024-01-01 00:00:00 UTC */
        log_add("warm: waiting for NTP (clock unset)...");
        long waited = 0;
        for (;;) {
            pthread_mutex_lock(&g_lock);
            int settled = g_ntp_settled;
            pthread_mutex_unlock(&g_lock);
            if (settled) { log_add("warm: NTP settled, downloading"); break; }
            if (waited >= 10000) { log_add("warm: NTP wait timeout, downloading anyway"); break; }
            usleep(100 * 1000);
            waited += 100;
        }
    }
    for (int port = 0; port < 2; port++) {
        int busy;
        pthread_mutex_lock(&g_lock); busy = g_worker_busy; pthread_mutex_unlock(&g_lock);
        if (busy) {
            log_add(port ? "warm: B_v skipped, worker busy" : "warm: B_h skipped, worker busy");
            continue;
        }
        int code = -1;
        if (wp_download_to_b(port, &code))
            log_add(port ? "warm: B_v ready" : "warm: B_h ready");
        else
            log_add(port ? "warm: B_v download failed" : "warm: B_h download failed");
    }
    return NULL;
}

void wp_warm_both_start(void)
{
    if (g_wp_warmed) return;
    g_wp_warmed = 1;   /* "started", once per boot -- see header */
    pthread_t th;
    if (pthread_create(&th, NULL, wp_warm_both_thread, NULL) != 0) {
        log_add("warm: thread start failed");
        return;
    }
    pthread_detach(th);
    log_add("warm: downloading one wallpaper per orientation");
}
/* v2.0.1: stop the AP daemons (hostapd + dhcp + captive portal +
 * wallpaper server). Used by the mode-switch state machine's STOP_OLD
 * step and its abort path. UI-thread safe (run_cmd + log_add only).
 * The old ap_start_thread / ap_stop_thread are DELETED: the switch is
 * now a main-thread state machine (src/mode_sm.c) -- the threads held
 * g_worker_busy for 7-30s with no timeout and wedged the whole UI on
 * "正忙，请稍等" (see mode_sm.c header). */
void ap_daemons_stop(void)
{
    run_cmd("killall hostapd dhcp_server wallpaper_server captive_portal 2>/dev/null; sleep 1");
    run_cmd("ip addr flush dev wlan0 2>/dev/null");
    pthread_mutex_lock(&g_lock); g_ap_on = 0; pthread_mutex_unlock(&g_lock);
    log_add("AP stopped");
}

/* v2.1: live wlan0 IPv4 address, for the manual-upload URL on the
 * wallpaper screen ("手动连接：http://<ip>:8080"). Read from the
 * interface every time -- never hardcoded (in this setup it is
 * 192.168.10.1, but the address is whatever the AP setup assigned).
 * Returns 1 and fills out with the dotted quad; 0 when wlan0 has no
 * IPv4 address (driver down / client mode without DHCP yet). */
int wp_ap_url(char *out, size_t n)
{
    if (!out || n == 0) return 0;
    struct ifaddrs *ifa = NULL, *p;
    if (getifaddrs(&ifa) != 0) return 0;
    int ok = 0;
    for (p = ifa; p; p = p->ifa_next) {
        if (!p->ifa_addr || p->ifa_addr->sa_family != AF_INET) continue;
        if (strcmp(p->ifa_name, "wlan0") != 0) continue;
        struct sockaddr_in *sin = (struct sockaddr_in *)p->ifa_addr;
        if (inet_ntop(AF_INET, &sin->sin_addr, out, (socklen_t)n)) ok = 1;
        break;
    }
    freeifaddrs(ifa);
    return ok;
}
