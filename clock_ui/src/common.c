/* common.c -- shared state, logging, shell helpers, UI widget helpers.
 * Moved verbatim from main_clock.c (v1.1); only `static` was dropped where
 * another file needs the symbol. No behaviour change. */
#include "common.h"
#include "screenshot.h"

volatile int g_running = 1;
volatile int g_wifi_quiet = 0;      /* v2.0.3: driver-reset quiet window (see common.h) */
pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
char g_log[8192];
char g_wifi_ssid[64] = "";
char g_wifi_status[128] = "";
int  g_wifi_ok = 0;
int  g_wifi_done = 0;
int  g_worker_busy = 0;
long g_worker_busy_since_ms = 0;   /* v2.0.1: when busy was set (watchdog) */
int  g_need_repaint = 0;           /* v2.0.2: driver reload done (worker thread) -> UI thread repaints the whole screen once, painting over any fbcon kernel text */
char g_scan_list[32][64];
int  g_scan_n = 0;
int  g_scan_done = 0;
char g_ntp_status[128] = "";
int  g_ntp_running = 0;   /* v2.5: NTP attempt in flight (net.c) */
int  g_ntp_settled = 0;   /* v2.5: latest NTP attempt finished (net.c) */
int  g_ntp_auto_min = 30; /* v2.15: NTP auto-sync interval (min), 0 = off */
long g_ntp_last = 0;      /* v2.15: last NTP sync trigger (time(NULL)), 0 = never */
char g_dl_status[256] = "";
int  g_ap_on = 0;
char g_cur_wallpaper[256] = "";
char g_pending_wallpaper[256] = "";
/* v1.9: wallpaper preview vs apply split. Random-wallpaper preview and
 * local-list selection only fill g_wp_preview_path + g_pending_preview;
 * only "设为壁纸" (or network auto-update) writes the current wallpaper. */
char g_wp_preview_path[256] = "";    /* file currently shown in the preview img */
char g_wp_preview_snap[256] = "";    /* v2.0.7: snapshot copy of the previewed image (see common.h) */
char g_pending_preview[256] = "";    /* worker -> UI: preview this file, do NOT apply */
int  g_wp_auto_min = 0;              /* auto-update interval (minutes), 0 = off */
long g_wp_auto_last = 0;             /* last auto-update time (time(NULL)) */
int  g_wp_random_apply = 0;          /* random thread mode: 1 = apply as wallpaper, 0 = preview only */

lv_obj_t *scr_boot, *scr_conn, *scr_time, *scr_menu;
lv_obj_t *scr_net, *scr_wp, *scr_comms, *scr_nes, *scr_dev, *scr_clock;
lv_obj_t *scr_chat;   /* v2.7: AI 对话屏（ui_chat.c 建） */
lv_obj_t *scr_wx;     /* v2.11: 天气屏（ui_weather.c 建） */
lv_obj_t *scr_games, *scr_gomoku, *scr_sudoku;   /* v2.12: 益智游戏（ui_games.c 建） */
lv_obj_t *scr_audio = NULL;   /* v2.17: 音频设置屏（ui_audio.c 建） */
lv_obj_t *scr_rec = NULL;     /* v2.18: 咪头测试屏（ui_rec.c 建） */
lv_obj_t *scr_mp3 = NULL;     /* v2.18: MP3播放屏（ui_mp3.c 建） */
lv_obj_t *g_boot_bar, *g_boot_label;
lv_obj_t *g_conn_status, *g_conn_log;
lv_obj_t *g_time_label, *g_date_label, *g_time_bg;
lv_obj_t *g_time_scrim = NULL, *g_time_label_shadow = NULL, *g_date_label_shadow = NULL;
lv_obj_t *g_net_list, *g_net_status, *g_pass_ta, *g_pass_kb, *g_pass_ssid_label;
lv_obj_t *g_wp_status, *g_wp_list, *g_wp_preview, *g_wp_src_label;
lv_obj_t *g_wp_ip_label = NULL;   /* v2.13: wallpaper screen IP hint line */
lv_obj_t *g_dev_text;
lv_obj_t *g_ntp_label;
lv_obj_t *g_ntp_auto_dd;   /* v2.15: NTP interval dropdown (ui_clock.c) */
lv_obj_t *g_roll_h, *g_roll_mi;
char g_sel_ssid[64] = "";
int  g_wp_source_net = 0;
int  g_boot_pct = 0;
int  g_time_pos = TIME_POS_CENTER;   /* v2.1: home time/date position (ui.conf) */
int  g_time_color = TIME_COLOR_GRAY; /* v2.9: home time/date font colour (ui.conf) */
int  g_toast_shot_hide = 1;          /* v2.1: hide toast in screenshots (ui.conf) */
int  g_orient_portrait = 0;          /* v2.3: home orientation (ui.conf orient=), see common.h */

void on_sigint(int sig) { (void)sig; g_running = 0; }
long now_ms(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec*1000L + ts.tv_nsec/1000000L; }
void log_add(const char *line)
{
    pthread_mutex_lock(&g_lock);
    size_t len = strlen(g_log);
    size_t add = strlen(line);
    if (len + add + 2 > sizeof(g_log)) {   /* 满了就丢掉最前面一半 */
        memmove(g_log, g_log + sizeof(g_log)/2, sizeof(g_log)/2);
        g_log[sizeof(g_log) - 1] = '\0';   /* v1.1: guarantee NUL so strlen() below is bounded */
        len = strlen(g_log);
    }
    snprintf(g_log + len, sizeof(g_log) - len, "%s\n", line);
    pthread_mutex_unlock(&g_lock);
    printf("[wifi] %s\n", line);
    fflush(stdout);
}
void set_status(const char *s) { pthread_mutex_lock(&g_lock); snprintf(g_wifi_status, sizeof(g_wifi_status), "%s", s); pthread_mutex_unlock(&g_lock); }
/* v1.3: 板上 udhcpc 不写 /etc/resolv.conf（实测为空），DNS 解析全败
 *（curl (6) Could not resolve host，ping 报 bad address）。
 * 只在文件缺失/为空/没有 nameserver 行时才写，不覆盖已有有效配置。 */
void ensure_dns(void)
{
    FILE *f = fopen("/etc/resolv.conf", "r");
    if (f) {
        char line[256]; int has_ns = 0;
        while (fgets(line, sizeof(line), f)) if (strstr(line, "nameserver")) { has_ns = 1; break; }
        fclose(f);
        if (has_ns) return;
    }
    f = fopen("/etc/resolv.conf", "w");
    if (!f) { log_add("ensure_dns: cannot write /etc/resolv.conf"); return; }
    fputs("nameserver 114.114.114.114\nnameserver 8.8.8.8\n", f);
    fclose(f);
    log_add("ensure_dns: wrote nameserver 114.114.114.114 + 8.8.8.8 to /etc/resolv.conf");
}
int read_saved_ssid(char *out, size_t n)
{
    FILE *f = fopen(CONF_PATH, "r");
    if (!f) return 0;
    char line[256]; int ok = 0;
    while (fgets(line, sizeof(line), f)) {
        char *p = strstr(line, "ssid=\"");
        if (p) { p += 6; char *e = strchr(p, '"'); if (e) *e = 0; snprintf(out, n, "%s", p); ok = 1; break; }
    }
    fclose(f);
    return ok;
}
int file_exists(const char *p) { struct stat st; return stat(p, &st) == 0; }
int run_cmd(const char *cmd) { int r = system(cmd); printf("[cmd] %s -> %d\n", cmd, r); fflush(stdout); return r; }
/* v2.0.1: set/clear the worker-busy flag with its timestamp, so the
 * watchdog below can tell a legitimately long worker (scan ~20s,
 * connect-new ~50s worst case) from a wedged one. */
void worker_busy_set(int v)
{
    pthread_mutex_lock(&g_lock);
    g_worker_busy = v;
    g_worker_busy_since_ms = v ? now_ms() : 0;
    pthread_mutex_unlock(&g_lock);
}
/* v2.0.1: last-resort recovery for a busy flag a dead worker left set
 * (board 2026-11-30: a wedged `iw scan` / a failed pthread_create could
 * leave busy=1 forever, which silently disabled every button on the
 * network and wallpaper screens). Runs on the UI thread every poll tick;
 * 90s is above every legitimate worker (longest is connect-new at ~50s),
 * so a force-clear can only fire on a genuinely stuck worker. The
 * worker itself, if still alive, clears busy again when it finally
 * returns -- clearing twice is harmless. */
void worker_busy_watchdog(void)
{
    pthread_mutex_lock(&g_lock);
    int busy = g_worker_busy;
    long since = g_worker_busy_since_ms;
    pthread_mutex_unlock(&g_lock);
    if (!busy || since == 0) return;
    if (now_ms() - since > 90000) {
        log_add("worker busy watchdog: busy >90s, force-cleared (worker wedged or died without clearing it)");
        pthread_mutex_lock(&g_lock);
        g_worker_busy = 0; g_worker_busy_since_ms = 0;
        snprintf(g_dl_status, sizeof(g_dl_status), "后台任务超时（90s），已强制恢复");
        pthread_mutex_unlock(&g_lock);
    }
}
void run_thread(void *(*fn)(void *))
{
    /* v2.0.1: the old code set busy=1 and NEVER checked pthread_create's
     * return value -- a failed create left busy=1 forever with no thread
     * to clear it (one of the three ways the UI wedged on "正忙，请稍等",
     * see mode_sm.c). Now a failed create clears busy immediately. */
    /* v2.0.3: quiet window (driver reset in progress) -- refuse to start
     * any worker that could issue a wifi command (scan/connect/download)
     * while rmmod/insmod runs. The button guards already refuse, this
     * is the backstop for any other caller (e.g. the wp auto-update). */
    if (g_wifi_quiet) {
        log_add("run_thread: refused, driver reset in progress (quiet window)");
        return;
    }
    pthread_t th;
    worker_busy_set(1);
    if (pthread_create(&th, NULL, fn, NULL) != 0) {
        worker_busy_set(0);
        log_add("run_thread: pthread_create FAILED, busy cleared (no thread started)");
        return;
    }
    pthread_detach(th);
}
int find_touch_device(char *out, size_t len)
{
    FILE *f = fopen("/proc/bus/input/devices", "r");
    if (!f) return 0;
    char line[256]; int in_touch = 0, found = 0;
    while (fgets(line, sizeof(line), f)) {
        if (line[0] == '\n') { in_touch = 0; continue; }
        if (strstr(line, "N: Name=") && (strcasestr(line, "ns2009") || strcasestr(line, "touch"))) in_touch = 1;
        if (in_touch && strstr(line, "H: Handlers=")) {
            char *e = strstr(line, "event");
            if (e) { snprintf(out, len, "/dev/input/event%d", atoi(e + 5)); found = 1; break; }
        }
    }
    fclose(f);
    return found;
}
/* v2.3: THE screen switch. Rotation is global to the display, so it
 * is applied here, once, for every transition -- no caller has to
 * remember it. Home (scr_time) gets the rotation the user selected
 * (portrait -> LV_DISP_ROT_90, see ORIENT_ROT in common.h); every
 * other screen is landscape (rotation NONE), so a menu / sub-screen
 * can never be shown rotated with a landscape layout. The rotation is
 * set BEFORE lv_scr_load: lv_disp_drv_update invalidates the active
 * screen, so rotating after the load would waste a redraw of the old
 * screen in the new orientation. orient_apply_rotation() itself is a
 * no-op when the rotation is already right, so the common case
 * (landscape -> landscape) costs nothing. */
void show(lv_obj_t *scr)
{
    orient_apply_rotation(scr == scr_time && g_orient_portrait);
    lv_scr_load(scr);
    if (scr == scr_time) home_apply_time_pos();
}
/* v1.5: log every menu-button press to serial so the next board run proves
 * whether the callback fires at all (v1.4 board report: button did nothing,
 * and there was no way to tell a dead callback from a swallowed tap). */
void goto_menu_cb(lv_event_t *e)
{
    (void)e;
    /* v2.2: a top-strip swipe that started on this button opens the
     * toast (its PRESSED/PRESSING bubble to the screen handler) -- the
     * release still delivers CLICKED to the button, because LVGL's act
     * object is sticky. Tell the swipe apart from a tap: if the toast
     * was just opened by this press, stay on this screen. */
    if (toast_consume_swipe_open()) {
        printf("[menu] goto_menu_cb: suppressed, swipe opened the toast\n");
        fflush(stdout);
        return;
    }
    printf("[menu] goto_menu_cb: scr_menu=%p (was scr=%p)\n", (void *)scr_menu, (void *)lv_scr_act());
    fflush(stdout);
    log_add("menu btn: goto scr_menu");
    show(scr_menu);
}
lv_obj_t *mk_label(lv_obj_t *par, const char *txt, const lv_font_t *font, uint32_t color, lv_align_t al, int x, int y)
{
    lv_obj_t *l = lv_label_create(par);
    lv_label_set_text(l, txt);
    if (font) lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_obj_align(l, al, x, y);
    /* v2.2: labels are display-only -- a clickable label claims the
     * press, so it never reaches the screen handler (toast show/hide
     * gestures, home tap hint). No mk_label label has an event
     * callback anywhere in the tree, so clearing CLICKABLE is safe
     * and presses fall through to the parent. (Labels created directly
     * with lv_label_create -- e.g. inside mk_btn, or the 系统说明 text
     * -- are cleared at their own creation site.) */
    lv_obj_clear_flag(l, LV_OBJ_FLAG_CLICKABLE);
    return l;
}
lv_obj_t *mk_btn(lv_obj_t *par, const char *txt, int x, int y, int w, int h, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *b = lv_btn_create(par);
    lv_obj_set_size(b, w, h);
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, x, y);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, FONT_CJK, 0);
    lv_obj_center(l);
    return b;
}
/* v1.5: mk_topbar rewritten -- the v1.4 version was the board-confirmed
 * "返回菜单点不了" bug. Root causes in LVGL 8.3 (lv_obj.c:436-441):
 * EVERY lv_obj_create() gets LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE
 * | SCROLL_ELASTIC | SCROLL_MOMENTUM | SCROLL_WITH_ARROW | GESTURE_BUBBLE
 * by default (lv_btn_create clears SCROLLABLE on the button itself, but a
 * plain container keeps it). v1.4 built:
 *   bar = lv_obj_create(scr)            -- clickable AND scrollable, 800x52
 *   mk_btn(bar, "返回菜单", ...)        -- child of the scrollable bar
 *   mk_label(bar, title, ...)           -- created AFTER the button, so the
 *                                          label is on top in z-order
 * A tap on the button could be claimed by the scrollable bar as a scroll /
 * gesture (and the screenshot top-down gesture is attached to the screen),
 * so LV_EVENT_CLICKED never reached goto_menu_cb -- while buttons that are
 * direct children of a screen worked fine. Fix, all at once:
 *   (a) the "返回菜单" button is a DIRECT child of the screen, created
 *       AFTER the bar and the title label, and moved to the foreground, so
 *       nothing can cover it;
 *   (b) the bar is non-scrollable (and its scroll-elastic/momentum flags
 *       are cleared) -- it can no longer swallow a tap as a scroll;
 *   (c) the title label is text-sized only and non-clickable /
 *       non-scrollable, so it can never cover the button in hit-testing;
 *   (d) [REMOVED in v2.0.2 -- see below] a tap anywhere else on the bar
 *       used to return to the menu; now only the explicit button does.
 * v1.9: (e) the bottom "返回菜单" button (mk_bottom_menu_btn, v1.5 (f))
 *       is REMOVED -- user asked for top-left only. The topbar button +
 *       the bar tap are the only ways back. (f) a "截图" button is added
 *       at the top-right of the bar (direct child of the screen, like the
 *       back button); the swipe-down screenshot gesture is disabled.
 * v2.0.2 (user 2026-11-30 23:13): (d) is REMOVED -- on every function
 *       sub-screen (net/wp/comms/nes/dev/clock, all built with
 *       mk_topbar) ONLY the explicit top-left "返回菜单" button goes
 *       back to the menu; tapping the topbar blank area does nothing.
 *       The bar is now non-clickable as well, so a tap on it cannot be
 *       mistaken for a menu request. The TIME screen is the home screen,
 *       not a function page -- its own tap / right-edge-swipe to enter
 *       the menu (ui_time.c) is untouched.
 * v2.1 (g): the top-right "截图" button is REMOVED from the topbar --
 * screenshots moved to the global toast (ui_toast.c). The topbar keeps
 * only the top-left "返回菜单" button.
 * v2.4 (h): the "返回菜单" button moves to the BOTTOM-RIGHT corner
 * (662,434)-(791,473), clear of the 48px toast trigger strip at the
 * top. The old top-left spot (8,6)-(138,46) sat inside the strip, so
 * every top-strip swipe started on the button (the v2.2 EVENT_BUBBLE +
 * toast_consume_swipe_open() workaround is kept as a safety net, but a
 * swipe can no longer start on this button). The top bar itself stays
 * (title only, centred, non-clickable). The three screens whose
 * bottom-right content reached into the button's rect had that content
 * shortened so it ends at y=420 (14px clear): 系统说明 box 412->360,
 * 设备详情 textarea 340->300, Nes游戏 list 360->320 (all scrollable,
 * so nothing is lost). 网络设置 has no bottom-right control except
 * the transient password keyboard (y 300..480 while open -- the button
 * is under it then; dismiss the keyboard with its ✓ first, as before
 * for every other bottom control). */
/* v2.9: the topbar with the back button at an explicit spot. mk_topbar
 * is the default (bottom-right); the chat + network screens pass their
 * own spot (see common.h). Everything else about the button is
 * identical: direct child of scr, created last + foreground, EVENT_BUBBLE
 * kept so a top-strip swipe starting on it still reaches the screen
 * handler (v2.2) and tap-outside-hide works while the toast is open. */
void mk_topbar_back_at(lv_obj_t *scr, const char *title,
                       int bx, int by, int bw, int bh)
{
    lv_obj_t *bar = lv_obj_create(scr);
    lv_obj_set_size(bar, HOR_RES, 52);
    lv_obj_align(bar, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x1a2733), 0);
    lv_obj_set_style_border_width(bar, 0, 0);
    lv_obj_set_style_radius(bar, 0, 0);
    lv_obj_set_style_pad_all(bar, 0, 0);
    lv_obj_clear_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(bar, LV_OBJ_FLAG_SCROLL_ELASTIC);
    lv_obj_clear_flag(bar, LV_OBJ_FLAG_SCROLL_MOMENTUM);
    lv_obj_clear_flag(bar, LV_OBJ_FLAG_SCROLL_WITH_ARROW);
    /* v2.0.2: NO tap-to-menu on the bar any more (see the header
     * comment above) -- the bar is decorative only, and non-clickable
     * so a tap on it is simply ignored instead of leaving the screen. */
    lv_obj_clear_flag(bar, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *t = mk_label(bar, title, FONT_CJK, 0xffffff, LV_ALIGN_CENTER, 0, 0);
    lv_obj_clear_flag(t, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(t, LV_OBJ_FLAG_SCROLLABLE);
    /* (a) button LAST, direct child of scr, foreground -- topmost object
     * at its own centre. (v2.4: bottom-right, 8px right / 6px bottom
     * margin -- see (h) above. EVENT_BUBBLE is kept: a press on the
     * button still bubbles to the screen handler, so tap-outside-hide
     * works while the toast is open; CLICKED still goes to the button
     * itself, and goto_menu_cb still consumes toast_consume_swipe_open()
     * as a safety net.) */
    lv_obj_t *b = mk_btn(scr, "返回菜单", bx, by, bw, bh, goto_menu_cb, NULL);
    lv_obj_add_flag(b, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_move_foreground(b);
    /* v2.1: NO screenshot button here any more (see the header comment
     * (g) above) -- screenshots live in the global toast. */
}

void mk_topbar(lv_obj_t *scr, const char *title)
{
    mk_topbar_back_at(scr, title, HOR_RES - 8 - 130, VER_RES - 6 - 40, 130, 40);
}
