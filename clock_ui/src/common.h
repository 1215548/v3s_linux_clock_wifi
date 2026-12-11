/* common.h -- v3s_clock_ui v1.2: shared state, paths, fonts, UI helpers.
 * Everything that more than one src file needs lives here.
 * Single source of truth for the v1.1 behaviour; this file only moves
 * declarations, it changes no behaviour. */
#ifndef COMMON_H
#define COMMON_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <signal.h>
#include <pthread.h>
#include <time.h>
#include <errno.h>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/socket.h>
#include <netdb.h>
#include <arpa/inet.h>
#include <poll.h>
#include <linux/input.h>
#include "lvgl/lvgl.h"

extern lv_font_t lv_font_gb2312_16;
extern lv_font_t lv_font_gb2312_28;  /* 28px, only the chars used by this UI (430 cps) */

#define HOR_RES 800
#define VER_RES 480
/* v2.3: portrait logical size (480x800). The panel stays physically
 * 800x480; LVGL rotates the logical screen (see ORIENT_ROT below). */
#define PORTRAIT_W 480
#define PORTRAIT_H 800
/* v2.0.3: single source of truth for the app version. main.c prints it
 * at startup, the 设备详情 screen shows it ("程序版本：v2.0.5"), so
 * every future build shows its own version with no extra per-build step. */
#define APP_VERSION "v2.21"
/* v2.3: orientation (home screen only; menu + sub-screens stay
 * landscape). g_orient_portrait: 0 = landscape (as before), 1 =
 * portrait. Persisted in ui.conf as orient=0/1 (ui_toast.c).
 * ROTATION (derived from draw_buf_rotate, lvgl/src/core/lv_refr.c --
 * do NOT guess from the constant name): LV_DISP_ROT_90 maps logical
 * (lx,ly) -> physical (ly, 479-lx), so the logical TOP edge is the
 * physical LEFT edge (x=0). The user turns the device 90 degrees
 * CLOCKWISE to view portrait (left edge up) -- that is the "portrait
 * = landscape rotated 90 degrees counterclockwise" the user confirmed
 * 2026-12-01. Verified twice: (a) the area transform in draw_buf_rotate
 * (ROT_90: y1/y2 from x1, x1/x2 from y1); (b) a pixel trace of
 * draw_buf_rotate_90 (2x3 area: physical(px,py) = logical(W-1-py, px)).
 * LVGL's input side is the exact inverse (indev_pointer_proc,
 * lvgl/src/core/lv_indev.c:346-354), so the app must NOT remap touch
 * points itself -- see touch_cal.c. Board confirmation: hold the device
 * with the LEFT edge up; the portrait top (time/date TOP position)
 * must be at the top; the serial "touch: phys ... -> log ..." line
 * must show logical points matching the tapped widget. */
#define ORIENT_ROT LV_DISP_ROT_90
#define WALLPAPER_PATH "/data/wallpaper.truecolor"
/* v2.3: portrait upload staging (landscape keeps the legacy name). */
#define WALLPAPER_PATH_V "/data/wallpaper_v.truecolor"
#define WALLPAPER_DIR  "/data/wallpaper"
/* v2.0.6: B (network cache) lives in its own subdir so the local list
 * (which scans WALLPAPER_DIR) never sees it.
 * v2.0.7: B is ONE file, WALLPAPER_NET_FILE -- the v2.0.6 ring of 10
 * (net_00.jpg..net_09.jpg + net_idx in wp.conf) is GONE. The 9 older
 * ring slots were unreachable from the UI (the list excludes net/, the
 * preview only ever shows the newest), so the ring only delayed
 * overwrites instead of being useful (user decision 2026-12-01). Every
 * download overwrites this same jpg; the preview staleness that the
 * ring used to (partly) paper over is fixed properly by the preview
 * snapshot instead (see WP_PREVIEW_SNAP_* below). */
#define WALLPAPER_NET_DIR "/data/wallpaper/net"
/* v2.3: two wallpaper sets -- landscape (_h) and portrait (_v). Every
 * set has its own CURRENT (A), net cache (B) and local library (F);
 * a file's shape is fixed by its path letter, never by its size
 * (480x800 and 800x480 .truecolor are both exactly 1,536,000 bytes).
 * The pre-v2.3 names now ARE the landscape files (so existing tests
 * and callers that use WALLPAPER_CURRENT / WALLPAPER_NET_FILE keep
 * working unchanged); the one-time migration (wp_migrate_stale_cache)
 * renames the old letter-less files (WALLPAPER_*_LEGACY below) onto
 * these _h names. */
#define WALLPAPER_NET_FILE "/data/wallpaper/net/current_h.jpg"
#define WALLPAPER_NET_FILE_V "/data/wallpaper/net/current_v.jpg"
#define WALLPAPER_NET_FILE_LEGACY "/data/wallpaper/net/current.jpg"
/* v2.3: preset wallpapers (fallback when an orientation has neither a
 * CURRENT nor a B cache): shipped in the zip as preset_h.jpg /
 * preset_v.jpg, installed to /data/wallpaper/. Excluded from F (see
 * wp_is_f_member) so the cap can never evict the fallback. */
#define WP_PRESET_H "/data/wallpaper/preset_h.jpg"
#define WP_PRESET_V "/data/wallpaper/preset_v.jpg"
/* v2.0.7: preview snapshot (see wp_preview_show). Whenever a preview is
 * shown, the source file is copied verbatim to the snapshot FIRST (same
 * ext: jpg stays jpg, .truecolor stays .truecolor, v2.1: .bmp stays .bmp),
 * and the preview is decoded/scaled FROM the snapshot. "设为壁纸" and
 * "保存网络壁纸" apply / save FROM THE SNAPSHOT (g_wp_preview_snap),
 * never from the original path -- so what the preview shows is exactly
 * what gets applied/saved, even if the B file is overwritten by a later
 * download before the user taps the button. The snapshot is overwritten
 * at each new preview, so it always represents "what is currently
 * previewed". The .tmp staging file is how a failed preview leaves the
 * previous snapshot intact: copy to .tmp, decode from .tmp, rename .tmp
 * -> snapshot only on success. Snapshot files are NOT F members (see
 * wp_is_f_member). */
#define WP_PREVIEW_SNAP_JPG "/data/wallpaper/preview_snapshot_h.jpg"
#define WP_PREVIEW_SNAP_TC  "/data/wallpaper/preview_snapshot_h.truecolor"
#define WP_PREVIEW_SNAP_BMP "/data/wallpaper/preview_snapshot_h.bmp"   /* v2.1: screenshot (.bmp) snapshot */
/* v2.3: snapshots carry the orientation letter of their source (these
 * are the _h ones; the _v twins are built by wp_snap_path_for in
 * wallpaper.c). A portrait snapshot decodes to 480x800, so the letter
 * must survive the copy. */
#define WP_PREVIEW_SNAP_JPG_V "/data/wallpaper/preview_snapshot_v.jpg"
#define WP_PREVIEW_SNAP_TC_V  "/data/wallpaper/preview_snapshot_v.truecolor"
#define WP_PREVIEW_SNAP_BMP_V "/data/wallpaper/preview_snapshot_v.bmp"
#define WP_PREVIEW_SNAP_TMP "/data/wallpaper/preview_snapshot.tmp"
/* v2.0.6: F (local library) cap -- at most this many image files in
 * WALLPAPER_DIR; saving one more evicts the oldest first. */
#define WP_LOCAL_CAP 50
/* v1.9: the wallpaper the time screen actually shows. "设为壁纸" copies
 * the chosen image here; the time screen only watches THIS file. The old
 * bug: it watched WALLPAPER_PATH (the web-upload target) and compared its
 * mtime against the mtime of whatever file load_truecolor() last loaded,
 * so returning home always reverted to the web-uploaded wallpaper.
 * v2.3: this name is now the LANDSCAPE current file
 * (current_h.truecolor); the portrait twin is WALLPAPER_CURRENT_V.
 * The old letter-less path survives only as WALLPAPER_CURRENT_LEGACY
 * for the one-time migration. */
#define WALLPAPER_CURRENT "/data/wallpaper/current_h.truecolor"
#define WALLPAPER_CURRENT_V "/data/wallpaper/current_v.truecolor"
#define WALLPAPER_CURRENT_LEGACY "/data/wallpaper/current.truecolor"
#define WALLPAPER_CONF    "/data/wallpaper/wp.conf"   /* source + auto interval */
#define NTP_CONF          "/data/ntp.conf"   /* v2.15: NTP auto-sync interval */
/* v2.1: UI preferences (toast + home time/date position), separate from
 * wp.conf so the wallpaper code never has to parse them.
 * v2.3: also orient=N (0 landscape, 1 portrait). */
#define UI_CONF_PATH      "/data/wallpaper/ui.conf"   /* time_pos=N, shot_hide=N, orient=N */
/* v2.1: home time/date position (toast dropdown, persisted in ui.conf):
 * 0 hidden, 1 centre, 2 bottom-left, 3 bottom-right, 4 top status-bar row. */
#define TIME_POS_HIDDEN 0
#define TIME_POS_CENTER 1
#define TIME_POS_BL     2
#define TIME_POS_BR     3
#define TIME_POS_TOP    4
/* v2.9: home time/date font colour (toast "时间颜色" dropdown, only
 * the home date/time; persisted in ui.conf as time_color=N).
 * Default TIME_COLOR_GRAY. The table lives in ui_time.c. */
#define TIME_COLOR_WHITE  0
#define TIME_COLOR_LTGRAY 1
#define TIME_COLOR_GRAY   2
#define TIME_COLOR_DKGRAY 3
#define TIME_COLOR_BLACK  4
#define TIME_COLOR_RED    5
#define TIME_COLOR_YELLOW 6
#define TIME_COLOR_GREEN  7
#define TIME_COLOR_BLUE   8
#define TIME_COLOR_COUNT  9
#define WALLPAPER_SIZE (HOR_RES * VER_RES * 4)   /* TRUE_COLOR 32bpp: 1536000 */
#define CONF_PATH      "/etc/wpa_supplicant.conf"
#define KO_PATH        "/ko_path"
#define ROM_DIR        "/usr/create_by_E/rom"
/* v2.16: NES emulator is FCEUX (r4, static, fbdev) instead of InfoNES.
 * FCEUX takes the ROM path as argv[1] and reads input through SDL's
 * evdev driver (SDL_VIDEODRIVER=evdev, set in the game child before
 * execl -- see nes.c). The pad daemon nespad injects the XLTCA29555
 * buttons as a uinput keyboard; it needs /dev/uinput, which needs the
 * uinput.ko module (reboot loses it -- see nes_ensure_uinput()).
 * UINPUT_KO_PATH is the board location we TRY first; it is NOT
 * verified -- the module's real board path is still unconfirmed
 * (see README v2.16). If it is not there, the game still starts. */
#define FCEUX_PATH     "/usr/bin/fceux"
#define NESPAD_PATH    "/usr/bin/nespad"
#define UINPUT_DEV     "/dev/uinput"
#define UINPUT_KO_PATH "/ko_path/uinput.ko"
#define HOSTAPD_CONF   "/etc/hostapd.conf"

#define FONT_CJK  (&lv_font_gb2312_16)
#define FONT_BIG  (&lv_font_montserrat_48)
#define FONT_MID  (&lv_font_gb2312_28)  /* v1.1: titles were Montserrat 28 (no CJK) -> missing-glyph warnings + crash */
#define FONT_SML  (&lv_font_montserrat_20)

/* --- shared state (worker threads write, UI timer reads; g_lock protects) --- */
extern pthread_mutex_t g_lock;
extern char g_log[8192];          /* English log ring buffer (append only) */
extern char g_wifi_ssid[64];
extern char g_wifi_status[128];   /* Chinese status: 正在连接/已连接/连接失败 */
extern int  g_wifi_ok;            /* 1 = connected */
extern int  g_wifi_done;          /* 1 = this connect attempt finished (ok or fail) */
extern int  g_worker_busy;        /* 1 = worker thread running a slow command */
extern long g_worker_busy_since_ms; /* v2.0.1: when busy was set (watchdog) */
extern int  g_need_repaint;       /* v2.0.2: driver reload done -> UI thread repaints whole screen once (fbcon kernel text) */
extern char g_scan_list[32][64];
extern int  g_scan_n;
extern int  g_scan_done;
extern char g_ntp_status[128];
/* v2.5: NTP attempt state (net.c). g_ntp_running = 1 while an NTP
 * attempt thread runs (guard: at most one at a time -- see
 * ntp_try_once_async); g_ntp_settled = 1 once the LATEST attempt has
 * finished (ok or fail), 0 while one is in flight or none has ever
 * run. A fresh attempt resets it to 0 first, so a waiter never
 * mistakes a stale settle for the new attempt's. The warm-up thread
 * waits on it only when the clock is unset (see wp_warm_both_thread).
 * Both are set only under g_lock. */
extern int g_ntp_running;
extern int g_ntp_settled;
/* v2.15: NTP auto-sync interval (minutes), 0 = off, default 30; and the
 * last time a sync was TRIGGERED (time(NULL)), 0 = never -- the
 * periodic check in ui_poll_cb fires when now - last >= interval*60.
 * Both are set only under g_lock. */
extern int g_ntp_auto_min;
extern long g_ntp_last;
extern char g_dl_status[256];
extern int  g_ap_on;
extern char g_cur_wallpaper[256];
extern char g_pending_wallpaper[256];  /* v1.1: worker only records the path; UI thread loads it */
extern char g_wp_preview_path[256];    /* v1.9: file shown in the wp preview img (ORIGINAL source path, for display + the B/F test) */
extern char g_wp_preview_snap[256];    /* v2.0.7: stable snapshot copy of the previewed image -- "设为壁纸" / "保存网络壁纸" MUST use this, never g_wp_preview_path */
extern char g_pending_preview[256];    /* v1.9: worker -> UI: preview only, do NOT apply */
extern int  g_wp_auto_min;             /* v1.9: auto-update interval (min), 0 = off */
extern long g_wp_auto_last;            /* v1.9: last auto-update (time(NULL)) */
extern int  g_wp_random_apply;         /* v1.9: random thread: 1 = apply, 0 = preview */
extern volatile int g_running;
/* v2.0.3: driver-reset quiet window (board 2026-12-01 00:37/00:40).
 * Set while a driver unload/reload is in progress (mode switch RESET,
 * boot SM LOADING, wifi_reset_driver). While set, wifi_probe() /
 * wifi_is_connected() return "not connected" WITHOUT running wpa_cli,
 * run_thread() refuses to start scan/connect/download workers, and the
 * scan thread aborts before `iw scan` -- so no new command can reach
 * the driver while rtw_ndev_uninit() runs. The hang it prevents:
 * safe_reboot.sh kills the app FIRST, so nothing touches the driver
 * during rmmod; the in-app switch keeps the app alive, and an
 * in-flight `iw scan` / wpa_cli wedges the module exit (the 90s
 * busy-watchdog can force-clear busy while a scan is still stuck in
 * `iw scan`, and a switch started after that rmmods into the scan). */
extern volatile int g_wifi_quiet;

/* --- screens and their widgets (defined in common.c, owned by ui_*.c builders) --- */
extern lv_obj_t *scr_boot, *scr_conn, *scr_time, *scr_menu;
extern lv_obj_t *scr_net, *scr_wp, *scr_comms, *scr_nes, *scr_dev, *scr_clock;
extern lv_obj_t *scr_chat;   /* v2.7: AI 对话屏（ui_chat.c 建） */
extern lv_obj_t *scr_wx;     /* v2.11: 天气屏（ui_weather.c 建） */
extern lv_obj_t *scr_games, *scr_gomoku, *scr_sudoku;   /* v2.12: 益智游戏（ui_games.c 建） */
extern lv_obj_t *scr_audio;   /* v2.17: 音频设置屏（ui_audio.c 建） */
extern lv_obj_t *scr_rec;     /* v2.18: 咪头测试屏（ui_rec.c 建） */
extern lv_obj_t *scr_mp3;     /* v2.18: MP3播放屏（ui_mp3.c 建） */
extern lv_obj_t *g_boot_bar, *g_boot_label;
extern lv_obj_t *g_conn_status, *g_conn_log;
extern lv_obj_t *g_time_label, *g_date_label, *g_time_bg;
/* v2.1: home time/date scrim + text shadows (ui_time.c). The scrim is a
 * semi-transparent dark rounded rect behind the text (true backdrop
 * blur is not available in LVGL 8.3 software rendering); the shadows
 * are offset dark copies of the two labels, drawn between scrim and
 * text. All five move together with the position option. */
extern lv_obj_t *g_time_scrim, *g_time_label_shadow, *g_date_label_shadow;
extern lv_obj_t *g_net_list, *g_net_status, *g_pass_ta, *g_pass_kb, *g_pass_ssid_label;
extern lv_obj_t *g_net_sel_btn;   /* v1.9: selected scan row (blue), cleared on rescan */
extern lv_obj_t *g_wp_status, *g_wp_list, *g_wp_preview, *g_wp_src_label;
extern lv_obj_t *g_wp_ip_label;   /* v2.13: wallpaper screen IP hint line */
extern lv_obj_t *g_dev_text;
extern lv_obj_t *g_ntp_label;
extern lv_obj_t *g_ntp_auto_dd;   /* v2.15: NTP interval dropdown (ui_clock.c) */
extern lv_obj_t *g_roll_h, *g_roll_mi;   /* v2.1: date is an lv_calendar now (ui_clock.c); only hour/minute rollers remain */
extern lv_obj_t *g_clock_cal;             /* v2.1: the calendar widget (ui_clock.c) */
extern lv_obj_t *g_clock_year_label;      /* v2.2: showed-year label under the calendar */
extern char g_sel_ssid[64];
extern int  g_wp_source_net;   /* 0 = local, 1 = network */
extern int  g_boot_pct;
/* v2.1: UI preferences (ui.conf, see ui_config_load/save in ui_toast.c).
 * g_time_pos: TIME_POS_* (default CENTER). g_toast_shot_hide: 1 = hide
 * the toast in screenshots (default), 0 = keep it. */
extern int  g_time_pos;
extern int  g_toast_shot_hide;
/* v2.9: home time/date font colour, TIME_COLOR_* (default GRAY).
 * Persisted in ui.conf as time_color=N; only the toast dropdown
 * writes it. */
extern int  g_time_color;
/* v2.3: home orientation (0 landscape, 1 portrait). Persisted in
 * ui.conf as orient=N; ui_apply_orientation() is the only writer. */
extern int  g_orient_portrait;

void on_sigint(int sig);
long now_ms(void);
void log_add(const char *line);
void set_status(const char *s);
void ensure_dns(void);   /* v1.3: udhcpc 后补写 DNS（板上 resolv.conf 为空） */
int  read_saved_ssid(char *out, size_t n);
int  file_exists(const char *p);
int  run_cmd(const char *cmd);
void worker_busy_set(int v);      /* v2.0.1: set/clear busy + timestamp */
void worker_busy_watchdog(void);  /* v2.0.1: force-clear a >90s stuck busy */
void run_thread(void *(*fn)(void *));
int  find_touch_device(char *out, size_t len);
void show(lv_obj_t *scr);
void goto_menu_cb(lv_event_t *e);
lv_obj_t *mk_label(lv_obj_t *par, const char *txt, const lv_font_t *font, uint32_t color, lv_align_t al, int x, int y);
lv_obj_t *mk_btn(lv_obj_t *par, const char *txt, int x, int y, int w, int h, lv_event_cb_t cb, void *ud);
void mk_topbar(lv_obj_t *scr, const char *title);  /* v2.4: bottom-right back button (was top-left
 * v1.9-v2.3); the top bar keeps only the centred title. See common.c. */
/* v2.9: same topbar, but the 返回菜单 button at (bx,by) size bw*bh
 * instead of the bottom-right default. Used by the AI 对话 screen
 * (607,122, next to the narrowed history box) and the 网络设置 screen
 * (662,100, same row as 扫描热点, clear of the password keyboard) --
 * the only two exceptions to the v2.4 bottom-right rule. */
void mk_topbar_back_at(lv_obj_t *scr, const char *title,
                       int bx, int by, int bw, int bh);

/* v2.1: global toast (ui_toast.c) -- lives on lv_layer_top, so it is
 * present on every screen. toast_init() is called from main() after
 * all screens are built; ui_config_load() must run BEFORE build_time()
 * because the home layout depends on g_time_pos. */
void ui_config_load(void);
void ui_config_save(void);
void toast_init(void);
void toast_show(void);
void toast_hide(void);
/* v2.17: transient message toast (ui_toast.c) -- a short centred label
 * on lv_layer_top(), auto-hidden after ~2.5 s. toast_show() only opens
 * the quick-settings shade; this is the message API. */
void toast_msg(const char *msg);
int  toast_is_open(void);
void toast_tick(void);
/* v2.1: shared gesture handler for the toast (PRESSED/PRESSING/
 * RELEASED). Screens without their own press handler get it attached
 * directly by toast_init(); scr_time / scr_menu call it from their own
 * handlers. (v2.2: scr_nes is attached too -- the game LIST screen;
 * only actual gameplay is out of LVGL's reach.) */
void toast_gesture_event(lv_event_t *e);
/* v2.2: 1 (once) if the press that just produced this CLICKED opened
 * the toast with a top-strip swipe -- goto_menu_cb uses it to tell a
 * swipe apart from a tap on the back button. Consuming clears it. */
int  toast_consume_swipe_open(void);
/* v2.3: orientation (ui_toast.c). ui_apply_orientation() is the only
 * writer of g_orient_portrait: it saves ui.conf, applies the rotation
 * (via show() -> orient_apply_rotation), makes sure a wallpaper exists
 * for the new orientation (CURRENT / B cache / preset / solid fill),
 * reloads the home background, jumps home, and -- when online -- starts
 * an immediate download for the new orientation. orient_apply_rotation()
 * is the low-level switch used by show(): it calls
 * lv_disp_set_rotation() only when the rotation actually changes and
 * re-lays out the toast. toast_apply_layout() (re)positions the toast
 * panel + children for the current orientation. ui_config_watch_tick()
 * (ui_poll_cb, every tick) notices ui.conf changes made by the web
 * server and applies them. */
void ui_apply_orientation(int portrait);
void orient_apply_rotation(int portrait);
void toast_apply_layout(void);
void ui_config_watch_tick(void);
/* v2.1: home time/date layout + hint/reveal tick (ui_time.c). */
void home_apply_time_pos(void);
/* v2.9: apply g_time_color to the home time/date labels (both
 * orientations, all positions). Called by home_apply_time_pos() and
 * by the toast colour dropdown. */
void home_apply_time_color(void);
void home_hint_tick(long now);
/* v2.1: time settings (ui_clock.c) -- the exact `date -s` command for a
 * date + time (pure, host-testable), and the calendar-selected date. */
void clock_build_date_cmd(char *out, size_t n, int y, int mo, int d, int h, int mi);
void clock_selected_ymd(int *y, int *mo, int *d);
/* v2.2: refresh the calendar + rollers + year label from the live
 * system time (ui_clock.c). ui_poll_cb calls it on entering the
 * time-setting screen and when an NTP sync completes there. */
void clock_refresh_from_system(void);
/* screen builders (one per file in src/ui_*.c) */
void wp_sync_switch_ui(void);   /* v2.0.1: grey/ungrey wp buttons while switching */
void wp_list_refresh(void);     /* v2.0.6: rebuild the local (F) file list */
void wp_ip_label_refresh(void); /* v2.13: refresh the IP hint line on scr_wp */
void net_sync_switch_ui(void);  /* v2.0.1: grey/ungrey net buttons while switching */
void build_boot(void);
void build_conn(void);
void build_time(void);
void build_menu(void);
void build_net(void);
void build_wp(void);
void build_comms(void);
void build_nes(void);
void build_dev(void);
void build_clock(void);
void build_audio(void);   /* v2.17: 音频设置屏（ui_audio.c 建） */
void build_rec(void);     /* v2.18: 咪头测试屏（ui_rec.c 建） */
void build_mp3(void);     /* v2.18: MP3播放屏（ui_mp3.c 建） */
void ui_poll_cb(lv_timer_t *t);
/* cross-screen callbacks used by ui_poll_cb (defined in ui_net.c) */
void net_list_btn_cb(lv_event_t *e);
void scan_btn_cb(lv_event_t *e);       /* v2.0.1: also used by test_mode_sm */
void restart_wifi_btn_cb(lv_event_t *e);

#endif /* COMMON_H */
