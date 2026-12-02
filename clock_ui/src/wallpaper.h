/* wallpaper.h -- see README.md v1.2 file map. */
#ifndef WALLPAPER_H
#define WALLPAPER_H
#include "common.h"
extern lv_img_dsc_t g_wp_dsc;
extern uint8_t *g_wp_px;
extern time_t g_wp_mtime;
int load_truecolor(const char *path);
/* v2.3: dimension-aware loader. load_truecolor() is the 800x480
 * wrapper. .truecolor has no header and 480x800 is the same 1,536,000
 * bytes as 800x480, so the caller MUST pass the shape the path letter
 * promises; a mismatch between the descriptor and the active
 * orientation is logged (it means a caller loaded the wrong set). */
int load_truecolor_wh(const char *path, int w, int h);
int ppm_to_truecolor(const char *ppm, const char *out);
int ppm_to_truecolor_wh(const char *ppm, const char *out, int w, int h);
int jpg_to_truecolor(const char *jpg, const char *out); /* v1.8: stb_image, baseline+progressive */
int jpg_to_truecolor_wh(const char *jpg, const char *out, int w, int h);
void *random_wallpaper_thread(void *arg);
void ap_daemons_stop(void);   /* v2.0.1: stop hostapd/dhcp/captive/wallpaper_server (used by mode_sm) */

/* v2.3: orientation of a wallpaper file, from its filename letter:
 * 0 = landscape (_h), 1 = portrait (_v), -1 = no letter (legacy file,
 * always 800x480, i.e. landscape). The letter is the char before the
 * extension, preceded by '_': current_h.truecolor, net/current_v.jpg,
 * saved_20261201_120000_h.jpg, screenshot_..._v.bmp. */
int wp_orient_of_path(const char *path);
/* v2.3: paths for one orientation: the CURRENT file (A) and the net
 * cache file (B). wp_net_path() (below) is the current-home-orientation
 * wrapper. */
void wp_current_path(int portrait, char *out, size_t n);
void wp_net_path_for(int portrait, char *out, size_t n);
/* v2.3: preview-snapshot path for one orientation + extension
 * (".jpg" / ".truecolor" / ".bmp"). */
void wp_snap_path_for(int portrait, const char *ext, char *out, size_t n);
/* v2.3: download URL for one orientation (picsum 800/480 vs 480/800). */
int wp_dl_url_for(int portrait, char *out, size_t n);
/* v2.3: load the CURRENT wallpaper of the active home orientation
 * into g_wp_px / g_wp_dsc and point g_time_bg at it (resizing the img
 * to the descriptor). 1 = a wallpaper is now showing. The fallback
 * chain lives in wp_orient_ensure_current(); this only loads. */
int wp_home_bg_apply(void);
/* v2.3: set-as-wallpaper guard (ui_wp.c): 1 = the file may be applied
 * (its letter matches the current screen orientation, or it has no
 * letter and the screen is landscape). A _v file on a landscape screen
 * (or _h on a portrait screen) must be refused with a prompt to switch
 * the screen first. */
int wp_can_apply(const char *path);
/* v2.3: make sure a CURRENT file exists for the orientation, in order:
 * CURRENT itself -> B cache decoded into CURRENT -> preset jpg decoded
 * into CURRENT. 1 = CURRENT now exists. Called by ui_apply_orientation
 * before the home background is (re)loaded. */
int wp_orient_ensure_current(int portrait);
/* v2.3: download orientation for random_wallpaper_thread: -1 = the
 * home orientation (default), else 0/1. Set by the caller before
 * run_thread(). */
extern int g_wp_dl_orient;
/* v2.3: boot warm-up (ui_poll_cb): once networking first succeeds,
 * download one wallpaper per orientation into the B caches, so a later
 * switch reads local files. 1 = the warm-up thread was started (once
 * per boot). */
extern int g_wp_warmed;
void *wp_warm_both_thread(void *arg);
void wp_warm_both_start(void);

/* v2.0.5: preview geometry. The preview box on scr_wp is 360x190 at
 * (420,224); the scaled image is centered inside it (see
 * wp_preview_scale / wp_preview_show).
 * v2.3: a portrait (_v) preview uses a TALL box in the same area --
 * 114x190 at (543,224): same height, width = 190*480/800, centered
 * horizontally inside the wide box. The wallpaper screen itself stays
 * landscape; only the preview box rotates with the file's letter. */
#define WP_PREVIEW_BOX_W 360
#define WP_PREVIEW_BOX_H 190
#define WP_PREVIEW_BOX_X 420
#define WP_PREVIEW_BOX_Y 224
#define WP_PREVIEW_BOX_W_V 114
#define WP_PREVIEW_BOX_H_V 190
#define WP_PREVIEW_BOX_X_V 543
#define WP_PREVIEW_BOX_Y_V 224
/* v2.0.5: the preview's own pixels + descriptor, fully separate from
 * g_wp_px / g_wp_dsc (which stay 800x480 for the time screen). The
 * buffer is sized for the whole box; the descriptor's w/h/data_size
 * are set to the actual scaled size per preview. */
extern uint8_t g_wp_preview_px[WP_PREVIEW_BOX_W * WP_PREVIEW_BOX_H * 4];
extern lv_img_dsc_t g_wp_preview_dsc;
/* v2.0.5: load a .truecolor file into a caller-supplied buffer.
 * Unlike load_truecolor() it never touches g_wp_px / g_wp_dsc -- for
 * the preview path, which must not clobber the time screen's pixels. */
int load_truecolor_into(const char *path, uint8_t *buf, size_t buf_size);
/* v2.1: 24-bit uncompressed BMP -> TRUE_COLOR (800x480 BGRA). Used for
 * screenshots so they can be previewed / applied from the wallpaper
 * list. Any source size is scaled (nearest neighbour). */
int bmp_to_truecolor(const char *bmp, const char *out);
/* v2.3: dimension-aware BMP loader. transpose=1 inverts the LVGL
 * ROT_90 display mapping (physical -> logical: dst(lx,ly) =
 * src(799-ly, lx)) -- for PORTRAIT screenshots, which are physical
 * 800x480 fb0 dumps of a rotated logical screen. Plain .bmp files
 * (landscape screenshots) use transpose=0. */
int bmp_to_truecolor_wh(const char *bmp, const char *out, int w, int h, int transpose);
/* v2.1: live wlan0 IPv4 address (dotted quad, no port). 0 = no address. */
int wp_ap_url(char *out, size_t n);
/* v2.0.5: scale a BGRA source image (src_w x src_h) into the preview
 * buffer, aspect-fit, area-average (box filter). Never upscales.
 * Sets g_wp_preview_dsc (w/h/data_size) and returns 1; out_w/out_h
 * receive the scaled size. */
int wp_preview_scale(const uint8_t *src, int src_w, int src_h, int *out_w, int *out_h);
/* v2.3: same scaler with an explicit fit box (the portrait preview
 * fits into 114x190, not 360x190). wp_preview_scale() above is the
 * landscape-box wrapper. */
int wp_preview_scale_box(const uint8_t *src, int src_w, int src_h, int box_w, int box_h, int *out_w, int *out_h);
/* v2.0.5: single preview entry -- show path scaled in g_wp_preview.
 * .jpg/.jpeg are decoded (existing jpg_to_truecolor) to the scratch
 * .truecolor file first; .truecolor files load directly. Never touches
 * g_wp_px / g_wp_dsc. Records the path in g_wp_preview_path (for
 * display + the B/F test) and -- v2.0.7 -- the snapshot path in
 * g_wp_preview_snap. SNAPSHOT RULE: the source is first copied verbatim
 * to a staging file (WP_PREVIEW_SNAP_TMP), decoded/scaled FROM the
 * staging file, and only on success is the staging file renamed onto
 * the snapshot (WP_PREVIEW_SNAP_JPG / _TC, same ext as the source), so
 * a failed preview leaves the previous snapshot intact. "设为壁纸" and
 * "保存网络壁纸" MUST use g_wp_preview_snap, never g_wp_preview_path:
 * what the preview shows is exactly what gets applied/saved, even if
 * the B file is overwritten by a later download in between. Returns 1
 * on success. */
int wp_preview_show(const char *path);
/* v1.9: set the current wallpaper from any image file (.truecolor direct
 * copy, .jpg/.jpeg decoded first). Writes the CURRENT of the file's
 * orientation (v2.3: from the filename letter; no letter = landscape)
 * and, when that orientation is the active home orientation, loads it
 * into g_time_bg / g_wp_dsc. Returns 1 on success. This is the ONLY way
 * the time screen's wallpaper changes -- the time screen watches the
 * CURRENT files, never the web-upload target. */
int wp_set_current(const char *path);
/* v2.0.6: A/B/C/F stores (see README). The arrays live ON DISK as
 * files + a filename list; only A (g_wp_px, 1.5MB) and C (preview
 * buffer, 273KB) hold pixels in RAM.
 * v2.0.7: B is ONE file (WALLPAPER_NET_FILE), not a ring -- the v2.0.6
 * ring (net_00..09.jpg + net_idx) is removed: its older slots were
 * unreachable from the UI, so it only delayed overwrites (user
 * decision 2026-12-01). Staleness is fixed by the preview snapshot
 * instead (see wp_preview_show above). */
int wp_is_net_path(const char *path);   /* 1 = path is inside WALLPAPER_NET_DIR (B) */
/* 1 = path is an F member: a regular image file directly in
 * WALLPAPER_DIR, not current.truecolor (A), not the upload staging
 * file wallpaper.truecolor, not the preview scratch file. */
int wp_is_f_member(const char *path);
int wp_local_count(void);               /* number of F members now */
/* B: the single network-cache file per orientation (WALLPAPER_NET_FILE
 * is the landscape one, WALLPAPER_NET_FILE_V the portrait one). Every
 * download overwrites the same jpg of its orientation -- no
 * timestamped .truecolor file any more, no ring, no index. Returns 1
 * on success. wp_net_path() is the current-home-orientation wrapper. */
int wp_net_path(char *out, size_t n);
/* Save src into F with a timestamped name (saved_*.jpg for JPEG,
 * upload_*.truecolor for .truecolor); the name carries the source's
 * orientation letter (v2.3: saved_<ts>_h.jpg / upload_<ts>_v.truecolor).
 * Enforces the WP_LOCAL_CAP cap by evicting the oldest F file first.
 * Returns 1 on success, dest path in out; *evicted (if non-NULL) is
 * set to 1 when an eviction happened. */
int wp_store_save_to_local(const char *src, char *out, size_t outn, int *evicted);
/* One-time migration (build_wp, once): delete the regenerable
 * picsum_*.truecolor cache files (their jpgs stay, as F members under
 * the cap). User data (upload_*, saved_*, everything else) is never
 * touched here -- it only leaves via the F cap, with notice.
 * v2.0.7: also deletes leftover v2.0.6 B-ring files (net/net_*.jpg) --
 * the ring is gone, B is one file now. The new B file
 * (net/current.jpg) is never touched here. */
void wp_migrate_stale_cache(void);
/* v2.0.4: screen-independent web-upload adoption -- a new upload is
 * adopted on any screen, within ~200ms of landing (see wallpaper.c). */
void wp_upload_watch_tick(void);
/* v1.9: persist / restore wallpaper source + auto-update interval
 * (/data/wallpaper/wp.conf: "source=local|net", "auto_min=N"). */
void wp_config_load(void);
void wp_config_save(void);

#endif /* WALLPAPER_H */
