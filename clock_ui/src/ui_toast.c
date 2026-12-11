/* ui_toast.c -- v2.1: global toast (quick-settings shade).
 *
 * A 96px panel on lv_layer_top(), so it is present on every screen.
 * It holds:
 *   (a) a 截图 button + a dropdown BEFORE it (隐藏Toast / 保留Toast,
 *       default hide) that decides whether the toast is in the shot;
 *   (b) a dropdown for the home time/date position (不显示 / 居中 /
 *       左下 / 右下 / 顶部, default 居中), persisted in ui.conf;
 *   (b3) v2.9: a dropdown for the home time/date font colour
 *       (白 / 浅灰 / 灰 / 深灰 / 黑 / 红 / 黄 / 绿 / 蓝, default 灰),
 *       persisted as time_color=N; only the home date/time follows it.
 *       Landscape row 1 ends with it; the network line moved to row 2
 *       (width-capped, ellipsis) so a long SSID cannot run off the edge.
 *   (c) a live network-status line (无网络 / 已连接 <ssid>);
 *   (d) live date + time (1s tick, updated by toast_tick()).
 *
 * Gestures (toast_gesture_event, PRESSED/PRESSING/RELEASED):
 *   show: swipe down starting in the top 48px strip, mostly vertical
 *         (down >= 40px, |dx| < dy/2). Blocked while any LVGL dropdown
 *         is open or the LVGL keyboard is visible, and never on the NES
 *         screen (the game owns the top swipe there).
 *   hide: swipe up on the toast (>= 40px up), or tap outside the toast
 *         (any press whose target is neither the toast panel nor an
 *         open dropdown list, while the toast is open).
 * The handler is attached to every screen that has no press handler of
 * its own (toast_init); scr_time / scr_menu call it from their own
 * handlers; scr_nes is attached too (the game LIST -- during actual
 * gameplay LVGL does not process input at all, FCEUX owns fb0, so
 * the list screen is safe).
 *
 * LVGL 8.3 has NO indev event callback (lv_indev_add_event_cb does not
 * exist in this tree), so there is no single global hook: the gesture
 * state machine runs from the per-screen handlers.
 *
 * v2.2 -- root cause of the v2.1 "toast is hard to trigger" reports,
 * verified in code + host probe (test/test_toast_screens.c). The
 * handler-on-the-screen design assumed a press stays on the screen,
 * but LVGL 8.3 re-targets a press MID-GESTURE (indev_proc_press,
 * lv_indev.c:840-870): while no scroll is active it re-searches the
 * object under the CURRENT point, starting from the current act
 * object -- and lv_indev_search_obj() can only move DOWN to a
 * descendant, never back up to an ancestor. So a downward swipe that
 * starts on empty top-strip area stops reaching the screen handler
 * the moment the finger moves onto a clickable descendant (the
 * 系统说明 text box at y=60, a wallpaper dropdown at y=64, ...), and
 * the show condition (dy >= 40, evaluated on PRESSING) is never seen
 * by the screen handler if the decisive sample lands on that child.
 * Two more defects in the same family: (a) the top strip is covered
 * by the topbar 返回菜单 button (8,6)-(138,46), which captures the
 * press -- without LV_OBJ_FLAG_EVENT_BUBBLE it never reaches the
 * screen handler, and the release still sends CLICKED to the button
 * (act object is sticky, indev_proc_release sends CLICKED to it
 * regardless of where the finger ended up), so a swipe from the
 * button navigated to the menu; (b) the strip was only 24px -- a
 * real finger's first-contact centroid is typically 20-40px below
 * the edge, so many swipes never started inside it; (c) scr_nes
 * was never attached in toast_init, and the old `lv_scr_act() !=
 * scr_nes` show-guard blocked the list screen outright.
 *
 * v2.4: defect (a) is gone by construction -- the 返回菜单 button
 * moved to the bottom-right corner (662,434)-(791,473), so a top-strip
 * swipe can no longer start on it. EVENT_BUBBLE on the button and
 * the toast_consume_swipe_open() suppression in goto_menu_cb are kept
 * as a safety net (they are now unreachable from a swipe, but still
 * make tap-outside-hide work when the toast is open). The strip now
 * holds only the non-clickable topbar on every screen.
 *
 * v2.2 fix:
 *   - strip 24 -> 48px (the top 48px holds only the topbar on every
 *     screen, verified from the layouts);
 *   - LV_OBJ_FLAG_EVENT_BUBBLE on the back button (mk_topbar) and
 *     on every interactive object a top-strip swipe can reach before
 *     dy >= 40 (top edge < 88px): the 系统说明 box, both wallpaper
 *     dropdowns, the 设备详情 refresh button. Their PRESSED /
 *     PRESSING / RELEASED now bubble to the screen handler, so the
 *     show condition is evaluated no matter which child owns the
 *     press. Taps still work: CLICKED goes to the child as before.
 *   - display-only labels are non-clickable (mk_label clears
 *     CLICKABLE), so presses on them fall through to the screen --
 *     this also makes tap-outside-hide work over large text areas
 *     (e.g. the 设备详情 text label) and makes home-screen taps on
 *     the time text reach scr_time.
 *   - the gesture origin is latched only on a genuinely new press:
 *     when the finger moves onto a child mid-gesture LVGL sends
 *     PRESS_LOST + a fresh PRESSED to the new act object, and
 *     re-latching on that bubbled PRESSED would reset the origin to
 *     the child's entry point (dy never reaches 40px). The handler
 *     ignores a PRESSED while a gesture is already in progress
 *     (g_press_valid still set).
 *   - scr_nes attached in toast_init and the scr_nes show-guard
 *     removed (the list screen is a normal LVGL screen).
 *   - a swipe that opens the toast must NOT also navigate: when the
 *     show fires, g_toast_swipe_opened is set; goto_menu_cb consumes
 *     it (toast_consume_swipe_open) and skips the navigation for
 *     that one CLICKED. The flag is cleared on every new PRESSED,
 *     so it can only suppress the CLICKED of the same press that
 *     opened the toast -- a later tap on the back button still
 *     returns to the menu.
 * Remaining known limit (by design): a swipe/tap that starts on a
 * clickable widget BELOW the top zone (a scan-list row, a ring
 * card, the calendar) still goes to that widget -- the toast show
 * only ever triggers from the top strip. While the toast is open,
 * tapping a button still performs the button's action; tap empty
 * area or swipe the toast up to dismiss it.
 *
 * v2.9: the same bubble rule now applies to the toast's OWN controls.
 * The new colour dropdown at (528,28) broke the (650,50) dismiss
 * point: a swipe up starting on it went to the dropdown only, so the
 * panel handler never saw the gesture and the toast stayed open.
 * All four toast dropdowns and the 截图 button now carry
 * LV_OBJ_FLAG_EVENT_BUBBLE, so a swipe up starting anywhere on the
 * panel dismisses it. Two follow-on effects of the sticky act
 * object are undone with g_toast_swipe_dismissed (set by the
 * swipe-up hide branch, cleared on every new PRESSED): the dropdown
 * class handler opens its list on RELEASED even after a swipe away,
 * so toast_dd_release_cb closes it again (user callbacks run after
 * the class handler in event_send_core); the 截图 button's CLICKED
 * would still take a screenshot, so toast_shot_cb consumes the flag
 * and returns. A plain tap leaves the flag clear and every control
 * behaves as before.
 *
 * Screenshot sequence (hide mode): hide toast -> lv_refr_now() so the
 * framebuffer is clean -> save BMP+PPM (screenshot_btn_cb) -> restore
 * the toast if it was open.
 *
 * Config file /data/wallpaper/ui.conf (NOT wp.conf -- the wallpaper
 * code never parses it):
 *   time_pos=N    0 hidden, 1 centre, 2 bottom-left, 3 bottom-right, 4 top
 *   shot_hide=N   1 hide toast in screenshots (default), 0 keep it
 *   orient=N      v2.3: 0 landscape (800x480, as before), 1 portrait
 *                 (home rotated 90 deg CCW, logical 480x800)
 *   time_color=N  v2.9: home time/date font colour, TIME_COLOR_*
 *                 (0 白 1 浅灰 2 灰 3 深灰 4 黑 5 红 6 黄 7 绿 8 蓝,
 *                 default 2 灰). Only the home date/time follows it.
 *
 * v2.3 -- portrait home screen. The toast gains an orientation
 * dropdown (横屏 / 竖屏) next to the time-position dropdown; it is
 * the only writer of g_orient_portrait (via ui_apply_orientation).
 * The panel is re-laid out per orientation (toast_apply_layout):
 * landscape keeps the 800px row, portrait fits in 480px (row 1:
 * shot dd / 截图 / orient dd; row 2: pos dd / net / short date-time;
 * hint hidden). Rotation itself is applied by show() ->
 * orient_apply_rotation() before every screen load, so the toast
 * layout always matches the screen it sits on. The web page shares
 * the same state through ui.conf (ui_config_watch_tick polls the
 * file's mtime; the wallpaper server rewrites it atomically via
 * POST /orient), so a change on either side shows up on the other.
 * ui_config_save() writes via tmp + rename for the same reason --
 * the watcher must never read a half-written file.
 * Missing file / bad lines -> defaults (centre, hide). */
#include "common.h"
#include "wallpaper.h"
#include "screenshot.h"
#include "wifi.h"   /* v2.3: wifi_live_connected() for the orientation-switch download */
#include "weather.h"   /* v2.11: wx_toast_suffix() for the network line */
#include "dbg.h"

#define TOAST_H 96
#define TOAST_TOP_STRIP 48   /* show-gesture start zone (v2.2: was 24 -- a
                              * finger's first contact is ~20-40px below
                              * the edge, so 24px almost never caught it) */
#define TOAST_SWIPE_MIN 40   /* px of mostly-vertical travel to show/hide */

static lv_obj_t *g_toast_panel = NULL;
static lv_obj_t *g_toast_net = NULL, *g_toast_dt = NULL;
static lv_obj_t *g_toast_shot_dd = NULL, *g_toast_pos_dd = NULL;
static lv_obj_t *g_toast_orient_dd = NULL;   /* v2.3: 横屏/竖屏 */
static lv_obj_t *g_toast_color_dd = NULL;    /* v2.9: 时间颜色 */
static lv_obj_t *g_toast_shot_btn = NULL;    /* v2.3: kept for toast_apply_layout */
static lv_obj_t *g_toast_hint = NULL;        /* v2.3: kept for toast_apply_layout */
static int g_toast_open = 0;
/* v2.9: set when an upward swipe DISMISSES the toast. Two consumers
 * undo what the same press would otherwise still deliver to the
 * widget it started on (the act object is sticky -- see the header
 * comment):
 *   - a toast dropdown's RELEASED handler opens its list even after
 *     a swipe away (btn_release_handler opens unconditionally when
 *     no scroll is active), so toast_dd_release_cb closes the list
 *     again when this flag is set;
 *   - the 截图 button's CLICKED would take a screenshot, so
 *     toast_shot_cb consumes the flag and returns without shooting.
 * Cleared on every new PRESSED and when consumed, so it can only
 * suppress the RELEASED/CLICKED of the press that dismissed the
 * toast. Set only by the swipe-up hide branch in
 * toast_gesture_event(). */
static int g_toast_swipe_dismissed = 0;

/* --- config -------------------------------------------------------- */
void ui_config_load(void)
{
    g_time_pos = TIME_POS_CENTER;
    g_toast_shot_hide = 1;
    g_orient_portrait = 0;
    g_time_color = TIME_COLOR_GRAY;
    FILE *f = fopen(UI_CONF_PATH, "r");
    if (!f) return;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        int v;
        if (sscanf(line, "time_pos=%d", &v) == 1 && v >= 0 && v <= 4) g_time_pos = v;
        else if (sscanf(line, "shot_hide=%d", &v) == 1 && (v == 0 || v == 1)) g_toast_shot_hide = v;
        else if (sscanf(line, "orient=%d", &v) == 1 && (v == 0 || v == 1)) g_orient_portrait = v;
        else if (sscanf(line, "time_color=%d", &v) == 1 && v >= 0 && v < TIME_COLOR_COUNT) g_time_color = v;
    }
    fclose(f);
}

void ui_config_save(void)
{
    /* v2.3: atomic write (tmp + rename) -- ui_config_watch_tick()
     * and the wallpaper server both read this file, and a reader
     * must never see a half-written line. Same filesystem, so the
     * rename is atomic. */
    char tmp[300];
    snprintf(tmp, sizeof(tmp), "%s.tmp", UI_CONF_PATH);
    FILE *f = fopen(tmp, "w");
    if (!f) { log_add("ui_config_save: cannot write ui.conf"); return; }
    fprintf(f, "time_pos=%d\nshot_hide=%d\norient=%d\ntime_color=%d\n", g_time_pos, g_toast_shot_hide, g_orient_portrait, g_time_color);
    if (fclose(f) != 0) { unlink(tmp); return; }
    if (rename(tmp, UI_CONF_PATH) != 0) {
        unlink(tmp);
        log_add("ui_config_save: rename failed");
    }
}

/* --- open-dropdown / visible-keyboard scan ------------------------- */
/* A dropdown is open when its list exists and is not hidden (the list
 * is created once in the constructor, hidden on close -- see
 * lv_dropdown_close). Walk a subtree; return 1 on the first hit. */
static int subtree_has_open_dropdown(lv_obj_t *root)
{
    if (!root) return 0;
    if (lv_obj_check_type(root, &lv_dropdown_class)) {
        lv_obj_t *list = lv_dropdown_get_list(root);
        if (list && !lv_obj_has_flag(list, LV_OBJ_FLAG_HIDDEN)) return 1;
    }
    if (lv_obj_check_type(root, &lv_keyboard_class)) {
        if (!lv_obj_has_flag(root, LV_OBJ_FLAG_HIDDEN)) return 1;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(root); i++)
        if (subtree_has_open_dropdown(lv_obj_get_child(root, i))) return 1;
    return 0;
}

/* 1 = a dropdown is open or the keyboard is visible anywhere (active
 * screen + the top layer, which holds the toast's own dropdowns). */
static int toast_blocked(void)
{
    if (subtree_has_open_dropdown(lv_scr_act())) return 1;
    if (subtree_has_open_dropdown(lv_layer_top())) return 1;
    return 0;
}

/* --- show / hide ---------------------------------------------------- */
void toast_show(void)
{
    if (!g_toast_panel || g_toast_open) return;
    lv_obj_clear_flag(g_toast_panel, LV_OBJ_FLAG_HIDDEN);
    g_toast_open = 1;
    toast_tick();   /* fill the lines immediately, not on the next tick */
}

/* v2.17: transient message toast -- a short centred label on
 * lv_layer_top(), auto-hidden after 2.5 s. (v2.17 note, now stale:
 * the 音频设置 buttons were placeholders then; v2.18 replaced them
 * with real screens, and toast_msg() is now used for status
 * messages like 录制失败 / 混音器不可用 / 正在录制，请先停止.)
 * NOTE: toast_show() only opens the quick-settings shade (no text
 * argument) -- there was no message-toast API before this version, so
 * toast_msg() is new. Same 2.5 s pattern as the screenshot toast
 * (screenshot.c: label + lv_timer_create, LVGL 8.3 has no
 * lv_timer_get_user_data -- user_data is a public field). A second
 * call while one is showing replaces the text and restarts the timer
 * (one label, one timer, never stacked). */
static lv_obj_t *g_toast_msg_label = NULL;
static lv_timer_t *g_toast_msg_timer = NULL;

static void toast_msg_timer_cb(lv_timer_t *t)
{
    (void)t;
    if (g_toast_msg_label) { lv_obj_del(g_toast_msg_label); g_toast_msg_label = NULL; }
    g_toast_msg_timer = NULL;
    lv_timer_del(t);
}

void toast_msg(const char *msg)
{
    if (!msg || !msg[0]) return;
    if (!lv_disp_get_default()) return;
    if (!g_toast_msg_label) {
        g_toast_msg_label = lv_label_create(lv_layer_top());
        lv_obj_set_style_text_font(g_toast_msg_label, FONT_CJK, 0);
        lv_obj_set_style_text_color(g_toast_msg_label, lv_color_hex(0xffffff), 0);
        lv_obj_set_style_bg_color(g_toast_msg_label, lv_color_hex(0x1a2733), 0);
        lv_obj_set_style_bg_opa(g_toast_msg_label, LV_OPA_COVER, 0);
        lv_obj_set_style_pad_all(g_toast_msg_label, 10, 0);
        lv_obj_set_style_radius(g_toast_msg_label, 6, 0);
        lv_obj_clear_flag(g_toast_msg_label, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_clear_flag(g_toast_msg_label, LV_OBJ_FLAG_SCROLLABLE);
    }
    lv_label_set_text(g_toast_msg_label, msg);
    lv_obj_align(g_toast_msg_label, LV_ALIGN_CENTER, 0, 0);
    lv_obj_move_foreground(g_toast_msg_label);
    if (g_toast_msg_timer) lv_timer_del(g_toast_msg_timer);
    g_toast_msg_timer = lv_timer_create(toast_msg_timer_cb, 2500, NULL);
}

void toast_hide(void)
{
    if (!g_toast_panel || !g_toast_open) return;
    /* close any open dropdown first -- its list is reparented to the
     * top layer on open and would otherwise float over the screen. */
    if (g_toast_shot_dd) lv_dropdown_close(g_toast_shot_dd);
    if (g_toast_pos_dd) lv_dropdown_close(g_toast_pos_dd);
    if (g_toast_orient_dd) lv_dropdown_close(g_toast_orient_dd);   /* v2.3 */
    if (g_toast_color_dd) lv_dropdown_close(g_toast_color_dd);     /* v2.9 */
    lv_obj_add_flag(g_toast_panel, LV_OBJ_FLAG_HIDDEN);
    g_toast_open = 0;
}

int toast_is_open(void) { return g_toast_open; }

/* --- live lines (called from ui_poll_cb every 200ms tick) ------------ */
void toast_tick(void)
{
    if (!g_toast_panel) return;
    pthread_mutex_lock(&g_lock);
    int ok = g_wifi_ok;
    char ssid[64]; snprintf(ssid, sizeof(ssid), "%s", g_wifi_ssid);
    pthread_mutex_unlock(&g_lock);
    static char last_net[128] = "", last_dt[96] = "";
    char nb[128];
    if (ok && ssid[0]) snprintf(nb, sizeof(nb), "已连接 %s", ssid);
    else snprintf(nb, sizeof(nb), "无网络");
    /* v2.11: append the weather when there is data ("已连接 <ssid> ·
     * 福州 28°C 多云"). The label is width-capped with an ellipsis
     * (LV_LABEL_LONG_DOT), so a long SSID + weather just truncates.
     * Bounded manual append (snprintf into the tail trips
     * -Wformat-truncation for the same safe truncation). */
    {
        char wx[64];
        wx_toast_suffix(wx, sizeof(wx));
        if (wx[0]) {
            size_t used = strlen(nb);
            size_t avail = sizeof(nb) - used - 1;
            const char *sep = " · ";
            size_t sl = strlen(sep), wl = strlen(wx);
            if (avail > sl) {
                memcpy(nb + used, sep, sl);
                used += sl; avail -= sl;
                if (wl > avail) wl = avail;
                memcpy(nb + used, wx, wl);
                nb[used + wl] = '\0';
            }
        }
    }
    if (strcmp(last_net, nb) != 0) {
        snprintf(last_net, sizeof(last_net), "%s", nb);
        lv_label_set_text(g_toast_net, nb);
    }
    time_t now = time(NULL); struct tm tmv; localtime_r(&now, &tmv);
    static const char *wd[] = {"星期日","星期一","星期二","星期三","星期四","星期五","星期六"};
    char db[96];
    if (g_orient_portrait) {
        /* v2.3: portrait toast is 480px wide -- the full date+time
         * line does not fit next to the network line, so use the
         * short form (no year, no seconds). */
        snprintf(db, sizeof(db), "%02d月%02d日 %s %02d:%02d",
                 tmv.tm_mon + 1, tmv.tm_mday, wd[tmv.tm_wday],
                 tmv.tm_hour, tmv.tm_min);
    } else {
        snprintf(db, sizeof(db), "%04d年%02d月%02d日 %s %02d:%02d:%02d",
                 tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday, wd[tmv.tm_wday],
                 tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
    }
    if (strcmp(last_dt, db) != 0) {
        snprintf(last_dt, sizeof(last_dt), "%s", db);
        lv_label_set_text(g_toast_dt, db);
    }
}

/* --- screenshot (toast button) -------------------------------------- */
static void toast_shot_cb(lv_event_t *e)
{
    /* v2.9: this press just dismissed the toast with an upward
     * swipe (the swipe started on the 截图 button) -- the CLICKED
     * the sticky act object still delivers must NOT take a
     * screenshot. Same consume pattern as toast_consume_swipe_open
     * for the back button. A plain tap leaves the flag clear. */
    if (g_toast_swipe_dismissed) {
        g_toast_swipe_dismissed = 0;
        return;
    }
    int hide = g_toast_shot_hide;
    int was_open = g_toast_open;
    if (hide && was_open) {
        toast_hide();
        /* force the redraw NOW -- without this the framebuffer still
         * shows the toast until the next lv_timer_handler pass, and
         * save_screenshot_* reads /dev/fb0 directly. */
        lv_refr_now(NULL);
    }
    screenshot_btn_cb(e);   /* saves BMP+PPM, shows the 2.5s hint */
    if (hide && was_open) toast_show();
}

/* --- dropdown callbacks --------------------------------------------- */
static void toast_shot_dd_cb(lv_event_t *e)
{
    lv_obj_t *dd = lv_event_get_target(e);
    g_toast_shot_hide = (lv_dropdown_get_selected(dd) == 0) ? 1 : 0;
    ui_config_save();
}

static void toast_pos_dd_cb(lv_event_t *e)
{
    lv_obj_t *dd = lv_event_get_target(e);
    g_time_pos = (int)lv_dropdown_get_selected(dd);
    ui_config_save();
    home_apply_time_pos();
}

/* v2.3: orientation dropdown (横屏 / 竖屏) -- the only UI entry
 * that changes the screen orientation. */
static void toast_orient_dd_cb(lv_event_t *e)
{
    lv_obj_t *dd = lv_event_get_target(e);
    ui_apply_orientation((int)lv_dropdown_get_selected(dd));
}

/* v2.9: home time/date font colour dropdown -- affects ONLY the home
 * date/time (home_apply_time_color), persisted as time_color=N. */
static void toast_color_dd_cb(lv_event_t *e)
{
    lv_obj_t *dd = lv_event_get_target(e);
    g_time_color = (int)lv_dropdown_get_selected(dd);
    ui_config_save();
    home_apply_time_color();
}

/* v2.3: (re)lay out the toast panel + children for the current
 * orientation. The panel stays 96px tall in both orientations; the
 * portrait rows are packed tighter (row 1 y=8, row 2 y=52) so the
 * 40px dropdowns still fit inside it.
 *   landscape (800 wide): row 1 shot dd / 截图 / pos dd / orient dd
 *     + net line; row 2 full hint + right-aligned date/time.
 *   portrait (480 wide): row 1 shot dd / 截图 / orient dd; row 2
 *     pos dd + net + short date/time; hint hidden.
 * Called by toast_init() and by orient_apply_rotation() on every
 * rotation change, including while the toast is open -- so any open
 * dropdown is closed first (its list is reparented to the top layer
 * and would otherwise float at the old spot). */
void toast_apply_layout(void)
{
    if (!g_toast_panel) return;
    if (g_toast_shot_dd) lv_dropdown_close(g_toast_shot_dd);
    if (g_toast_pos_dd) lv_dropdown_close(g_toast_pos_dd);
    if (g_toast_orient_dd) lv_dropdown_close(g_toast_orient_dd);
    if (g_toast_color_dd) lv_dropdown_close(g_toast_color_dd);
    lv_obj_set_size(g_toast_panel, g_orient_portrait ? PORTRAIT_W : HOR_RES, TOAST_H);
    if (!g_orient_portrait) {
        lv_obj_align(g_toast_shot_dd, LV_ALIGN_TOP_LEFT, 12, 28);
        lv_obj_align(g_toast_shot_btn, LV_ALIGN_TOP_LEFT, 152, 28);
        lv_obj_align(g_toast_pos_dd, LV_ALIGN_TOP_LEFT, 248, 28);
        lv_obj_align(g_toast_orient_dd, LV_ALIGN_TOP_LEFT, 388, 28);
        /* v2.9: colour dropdown ends row 1 (same 132x40 as the other
         * dropdowns); the network line moves to row 2 so a long SSID
         * can no longer run off the right edge. */
        lv_obj_set_size(g_toast_color_dd, 132, 40);
        lv_obj_align(g_toast_color_dd, LV_ALIGN_TOP_LEFT, 528, 28);
        lv_obj_set_width(g_toast_net, 260);
        lv_obj_align(g_toast_net, LV_ALIGN_TOP_LEFT, 12, 72);
        lv_obj_align(g_toast_dt, LV_ALIGN_TOP_RIGHT, -12, 72);
        lv_obj_clear_flag(g_toast_hint, LV_OBJ_FLAG_HIDDEN);
        lv_obj_align(g_toast_hint, LV_ALIGN_TOP_LEFT, 284, 72);
    } else {
        lv_obj_align(g_toast_shot_dd, LV_ALIGN_TOP_LEFT, 12, 8);
        lv_obj_align(g_toast_shot_btn, LV_ALIGN_TOP_LEFT, 152, 8);
        lv_obj_align(g_toast_orient_dd, LV_ALIGN_TOP_LEFT, 248, 8);
        /* v2.9: portrait is 480 wide -- the colour dropdown is
         * narrowed to 80px (its options are 1-2 chars) at the end
         * of row 1. */
        lv_obj_set_size(g_toast_color_dd, 80, 40);
        lv_obj_align(g_toast_color_dd, LV_ALIGN_TOP_LEFT, 388, 8);
        lv_obj_align(g_toast_pos_dd, LV_ALIGN_TOP_LEFT, 12, 52);
        /* v2.9: portrait row 2 is tight (pos dd + net + short date/time)
         * -- cap the network line so it cannot run into the date/time. */
        lv_obj_set_width(g_toast_net, 110);
        lv_obj_align(g_toast_net, LV_ALIGN_TOP_LEFT, 152, 52);
        lv_obj_align(g_toast_dt, LV_ALIGN_TOP_RIGHT, -12, 52);
        lv_obj_add_flag(g_toast_hint, LV_OBJ_FLAG_HIDDEN);
    }
    toast_tick();   /* reformat the date/time line for the new width */
}

/* v2.3: apply the display rotation for the home screen. Called by
 * show() BEFORE lv_scr_load on every screen switch, so the rotation
 * always matches the screen about to be shown. No-op when the
 * rotation is already right (the common landscape -> landscape
 * case costs nothing). The toast is re-laid out on a real change. */
void orient_apply_rotation(int portrait)
{
    lv_disp_t *disp = lv_disp_get_default();
    if (!disp) return;
    lv_disp_rot_t want = portrait ? ORIENT_ROT : LV_DISP_ROT_NONE;
    if (lv_disp_get_rotation(disp) == want) return;
    lv_disp_set_rotation(disp, want);
    toast_apply_layout();
}

/* v2.3: THE orientation switch (toast dropdown + web page + config
 * watcher all funnel here). Saves ui.conf, makes sure a wallpaper
 * exists for the new orientation (CURRENT -> B cache -> preset),
 * reloads the home background, rotates the home screen at once via
 * show(), and -- when online -- immediately downloads a fresh
 * wallpaper for the new orientation and applies it. */
void ui_apply_orientation(int portrait)
{
    portrait = portrait ? 1 : 0;
    if (portrait == g_orient_portrait) return;
    g_orient_portrait = portrait;
    ui_config_save();
    wp_orient_ensure_current(portrait);
    wp_home_bg_apply();
    show(scr_time);
    if (wifi_live_connected()) {
        pthread_mutex_lock(&g_lock);
        g_wp_dl_orient = portrait;
        g_wp_random_apply = 1;   /* download AND apply, not preview-only */
        pthread_mutex_unlock(&g_lock);
        run_thread(random_wallpaper_thread);
    }
}

/* v2.3: watch ui.conf for changes made OUTSIDE this process (the
 * wallpaper server rewrites it on POST /orient). Called every tick
 * from ui_poll_cb. Parses into temp vars seeded from the current
 * values, so a truncated / half-written read changes nothing; the
 * writer saves atomically (tmp + rename) anyway. Applies orientation
 * / time-pos / shot-hide changes and syncs the toast dropdowns, so a
 * web-side change shows up in the toast too. lv_dropdown_set_selected
 * does not send VALUE_CHANGED (lv_dropdown.c), so syncing the
 * dropdowns cannot re-trigger the callbacks. */
void ui_config_watch_tick(void)
{
    struct stat st;
    if (stat(UI_CONF_PATH, &st) != 0) return;
    static struct timespec last = {0, 0};
    if (st.st_mtim.tv_sec == last.tv_sec && st.st_mtim.tv_nsec == last.tv_nsec) return;
    last = st.st_mtim;
    int time_pos = g_time_pos, shot_hide = g_toast_shot_hide, orient = g_orient_portrait;
    int time_color = g_time_color;
    FILE *f = fopen(UI_CONF_PATH, "r");
    if (!f) return;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        int v;
        if (sscanf(line, "time_pos=%d", &v) == 1 && v >= 0 && v <= 4) time_pos = v;
        else if (sscanf(line, "shot_hide=%d", &v) == 1 && (v == 0 || v == 1)) shot_hide = v;
        else if (sscanf(line, "orient=%d", &v) == 1 && (v == 0 || v == 1)) orient = v;
        else if (sscanf(line, "time_color=%d", &v) == 1 && v >= 0 && v < TIME_COLOR_COUNT) time_color = v;
    }
    fclose(f);
    if (orient != g_orient_portrait) ui_apply_orientation(orient);
    if (time_pos != g_time_pos) {
        g_time_pos = time_pos;
        home_apply_time_pos();
    }
    if (shot_hide != g_toast_shot_hide) g_toast_shot_hide = shot_hide;
    if (time_color != g_time_color) {
        g_time_color = time_color;
        home_apply_time_color();
    }
    if (g_toast_pos_dd) lv_dropdown_set_selected(g_toast_pos_dd, (uint16_t)g_time_pos);
    if (g_toast_shot_dd) lv_dropdown_set_selected(g_toast_shot_dd, g_toast_shot_hide ? 0 : 1);
    if (g_toast_orient_dd) lv_dropdown_set_selected(g_toast_orient_dd, (uint16_t)g_orient_portrait);
    if (g_toast_color_dd) lv_dropdown_set_selected(g_toast_color_dd, (uint16_t)g_time_color);
}

/* LV_EVENT_READY fires when the dropdown list opens ("to allow styling
 * the list", lv_dropdown.c): give the list the CJK font (the default
 * theme font has no CJK glyphs, so the options would render blank) and
 * a dark background to match this UI. */
static void toast_dd_ready_cb(lv_event_t *e)
{
    lv_obj_t *dd = lv_event_get_target(e);
    lv_obj_t *list = lv_dropdown_get_list(dd);
    if (!list) return;
    lv_obj_set_style_text_font(list, FONT_CJK, 0);
    lv_obj_set_style_bg_color(list, lv_color_hex(0x1a2733), 0);
    lv_obj_set_style_text_color(list, lv_color_hex(0xffffff), 0);
}

/* v2.9: RELEASED on a toast dropdown. LVGL's class handler runs
 * BEFORE user callbacks (event_send_core: class base, then the
 * object's own callbacks), so by the time this runs
 * btn_release_handler has already opened the list for this press.
 * If this press just dismissed the toast with an upward swipe, close
 * the list again -- otherwise a floating dropdown list would stay
 * on screen after the toast hid. A plain tap leaves the flag clear
 * and the list opens normally. */
static void toast_dd_release_cb(lv_event_t *e)
{
    if (g_toast_swipe_dismissed) {
        g_toast_swipe_dismissed = 0;
        lv_dropdown_close(lv_event_get_target(e));
    }
}

static lv_obj_t *toast_mk_dropdown(lv_obj_t *par, const char *opts, int x, int sel, lv_event_cb_t cb)
{
    lv_obj_t *dd = lv_dropdown_create(par);
    lv_dropdown_set_options(dd, opts);
    lv_dropdown_set_selected(dd, (uint16_t)sel);
    lv_obj_set_size(dd, 132, 40);
    lv_obj_align(dd, LV_ALIGN_TOP_LEFT, x, 28);
    lv_obj_set_style_text_font(dd, FONT_CJK, 0);
    lv_obj_set_style_bg_color(dd, lv_color_hex(0x24405a), 0);
    lv_obj_set_style_text_color(dd, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_border_color(dd, lv_color_hex(0x00d4ff), 0);
    lv_obj_set_style_border_width(dd, 1, 0);
    lv_obj_set_style_radius(dd, 8, 0);
    lv_obj_add_event_cb(dd, cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(dd, toast_dd_ready_cb, LV_EVENT_READY, NULL);
    /* v2.9: EVENT_BUBBLE so PRESSED/PRESSING/RELEASED reach the
     * panel's toast_gesture_event -- without it a swipe up starting
     * on a dropdown goes to the dropdown only and never dismisses
     * the toast (the v2.9 colour dropdown at (528,28) broke the
     * (650,50) dismiss point this way). Taps still work: CLICKED
     * goes to the dropdown as before, and the release-guard above
     * only closes a list opened by a swipe-dismiss press. */
    lv_obj_add_flag(dd, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_add_event_cb(dd, toast_dd_release_cb, LV_EVENT_RELEASED, NULL);
    return dd;
}

/* --- gestures -------------------------------------------------------- */
static int toast_obj_is_or_under(lv_obj_t *o, lv_obj_t *ancestor)
{
    while (o) {
        if (o == ancestor) return 1;
        o = lv_obj_get_parent(o);
    }
    return 0;
}

/* Is the current press target inside the toast panel, or inside any
 * open dropdown list? (The list is reparented to the screen/top layer
 * on open, so it is NOT a child of the toast panel -- check every open
 * list explicitly.) */
static int press_in_open_list(lv_obj_t *root, lv_obj_t *t)
{
    if (!root || !t) return 0;
    if (lv_obj_check_type(root, &lv_dropdown_class)) {
        lv_obj_t *list = lv_dropdown_get_list(root);
        if (list && !lv_obj_has_flag(list, LV_OBJ_FLAG_HIDDEN) &&
            toast_obj_is_or_under(t, list)) return 1;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(root); i++)
        if (press_in_open_list(lv_obj_get_child(root, i), t)) return 1;
    return 0;
}

static int toast_press_target_inside(void)
{
    lv_obj_t *t = lv_indev_get_obj_act();
    if (!t) return 0;
    if (toast_obj_is_or_under(t, g_toast_panel)) return 1;
    if (press_in_open_list(lv_scr_act(), t)) return 1;
    if (press_in_open_list(lv_layer_top(), t)) return 1;
    return 0;
}

static int g_press_x0 = 0, g_press_y0 = 0, g_press_valid = 0;
static int g_press_blocked = 0;   /* latched at PRESSED time (see below) */
/* v2.2: set when a downward swipe OPENS the toast. goto_menu_cb
 * consumes it (toast_consume_swipe_open) and skips the menu navigation
 * for the CLICKED that the same press delivers to the back button
 * (the act object is sticky -- see the header comment). Cleared on
 * every new PRESSED, so it can only suppress the CLICKED of the press
 * that opened the toast. */
static int g_toast_swipe_opened = 0;

int toast_consume_swipe_open(void)
{
    int v = g_toast_swipe_opened;
    g_toast_swipe_opened = 0;
    return v;
}
/* latched at PRESSED time: was any dropdown open / keyboard visible
 * when this gesture STARTED? Must be latched, not re-checked on
 * PRESSING: LVGL sends LV_EVENT_PRESSED to the target FIRST and only
 * then defocus-closes the previously open dropdown
 * (indev_proc_press -> indev_click_focus -> LV_EVENT_DEFOCUSED ->
 * lv_dropdown_close), so by PRESSING time the dropdown is already
 * closed and a live check would wrongly allow the toast. */

void toast_gesture_event(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t *indev = lv_indev_get_act();
    if (!indev || !g_toast_panel) return;
    lv_point_t pt;
    lv_indev_get_point(indev, &pt);

    if (code == LV_EVENT_PRESSED) {
        /* Latch the gesture start ONLY for a genuinely new press.
         * When the finger moves from the screen onto a clickable
         * child mid-gesture, LVGL sends PRESS_LOST to the screen and
         * a FRESH PRESSED to the new act object (indev_proc_press) --
         * that PRESSED bubbles back here, and re-latching on it would
         * reset the origin to the child's entry point, so dy would
         * never reach 40px and the toast would never open (this is
         * exactly what the 系统说明 box did: PRESSED at (400,70)
         * after the swipe started at (400,10)). g_press_valid is
         * still set from the real press start, so the re-targeted
         * PRESSED is recognised and ignored. */
        if (!g_press_valid) {
            g_press_x0 = pt.x; g_press_y0 = pt.y; g_press_valid = 1;
            g_press_blocked = toast_blocked();
            g_toast_swipe_opened = 0;   /* a new press ends the previous gesture */
            g_toast_swipe_dismissed = 0;
        }
        /* tap-outside hides -- only for presses that start while the
         * toast is open, and never for presses on the toast itself or
         * on an open dropdown list (those select / interact). */
        if (g_toast_open && !toast_press_target_inside()) toast_hide();
        return;
    }
    if (!g_press_valid) return;

    if (code == LV_EVENT_PRESSING || code == LV_EVENT_RELEASED) {
        int dx = pt.x - g_press_x0, dy = pt.y - g_press_y0;
        int adx = dx < 0 ? -dx : dx;
        if (!g_toast_open) {
            /* show: started in the top 48px strip, moved down >= 40px,
             * mostly vertical. Blocked when a dropdown was open / the
             * keyboard visible at press time (latched -- see above).
             * Checked on every step so a fast swipe is caught on
             * RELEASED even if PRESSING never sampled it. (v2.2: the
             * old `lv_scr_act() != scr_nes` guard is gone -- scr_nes
             * is the game LIST screen; during gameplay LVGL does not
             * process input at all, so nothing needs guarding here.)
             * The flag lets goto_menu_cb tell this swipe apart from a
             * tap on the back button. */
            if (g_press_y0 < TOAST_TOP_STRIP &&
                dy >= TOAST_SWIPE_MIN && adx < dy / 2 && !g_press_blocked) {
                toast_show();
                g_toast_swipe_opened = 1;
            }
        } else {
            /* hide: swipe up on the toast (>= 40px up from a press
             * that started on the toast panel itself). v2.9: set
             * g_toast_swipe_dismissed so the dropdown release-guard
             * and the screenshot button can undo what this same
             * press would otherwise still deliver (see the flag's
             * comment). */
            if (dy <= -TOAST_SWIPE_MIN && g_press_y0 < TOAST_H &&
                toast_obj_is_or_under(lv_indev_get_obj_act(), g_toast_panel)) {
                g_toast_swipe_dismissed = 1;
                toast_hide();
            }
        }
        if (code == LV_EVENT_RELEASED) g_press_valid = 0;
        return;
    }
}

/* --- build ----------------------------------------------------------- */
void toast_init(void)
{
    ui_config_load();
    lv_obj_t *layer = lv_layer_top();
    g_toast_panel = lv_obj_create(layer);
    lv_obj_set_size(g_toast_panel, HOR_RES, TOAST_H);
    lv_obj_align(g_toast_panel, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_set_style_bg_color(g_toast_panel, lv_color_hex(0x1a1d22), 0);
    lv_obj_set_style_bg_opa(g_toast_panel, 235, 0);
    lv_obj_set_style_border_color(g_toast_panel, lv_color_hex(0x333a44), 0);
    lv_obj_set_style_border_width(g_toast_panel, 0, 0);
    lv_obj_set_style_border_side(g_toast_panel, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_radius(g_toast_panel, 0, 0);
    lv_obj_set_style_pad_all(g_toast_panel, 0, 0);
    lv_obj_clear_flag(g_toast_panel, LV_OBJ_FLAG_SCROLLABLE);
    /* swipe-up / tap handling on the panel's own empty area */
    lv_obj_add_event_cb(g_toast_panel, toast_gesture_event, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(g_toast_panel, toast_gesture_event, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(g_toast_panel, toast_gesture_event, LV_EVENT_RELEASED, NULL);

    /* (a) screenshot hide/keep dropdown, then the 截图 button */
    g_toast_shot_dd = toast_mk_dropdown(g_toast_panel, "隐藏Toast\n保留Toast", 12,
                                        g_toast_shot_hide ? 0 : 1, toast_shot_dd_cb);
    g_toast_shot_btn = mk_btn(g_toast_panel, "截图", 152, 28, 84, 40, NULL, NULL);
    lv_obj_add_event_cb(g_toast_shot_btn, toast_shot_cb, LV_EVENT_CLICKED, NULL);
    /* v2.9: EVENT_BUBBLE, same reason as the dropdowns above -- a
     * swipe up starting on the 截图 button must reach the panel
     * handler and dismiss the toast instead of being swallowed. The
     * CLICKED it would still deliver is consumed by toast_shot_cb
     * via g_toast_swipe_dismissed (same pattern as
     * toast_consume_swipe_open for the back button). */
    lv_obj_add_flag(g_toast_shot_btn, LV_OBJ_FLAG_EVENT_BUBBLE);
    /* (b) home time/date position dropdown */
    g_toast_pos_dd = toast_mk_dropdown(g_toast_panel, "不显示\n居中\n左下\n右下\n顶部", 248,
                                       g_time_pos, toast_pos_dd_cb);
    /* (b2) v2.3: orientation dropdown -- 横屏 / 竖屏, next to (b). */
    g_toast_orient_dd = toast_mk_dropdown(g_toast_panel, "横屏\n竖屏", 388,
                                          g_orient_portrait, toast_orient_dd_cb);
    /* (b3) v2.9: home time/date font colour dropdown -- only the home
     * date/time follows it (default 灰). Creation spot is the
     * landscape one; toast_apply_layout() re-places it per orientation. */
    g_toast_color_dd = toast_mk_dropdown(g_toast_panel, "白\n浅灰\n灰\n深灰\n黑\n红\n黄\n绿\n蓝", 528,
                                         g_time_color, toast_color_dd_cb);
    /* (c) live network status -- v2.9: row 2 now (see
     * toast_apply_layout); width-capped with an ellipsis so a long
     * SSID can no longer run into the hint / date-time. */
    g_toast_net = mk_label(g_toast_panel, "无网络", FONT_CJK, 0x00d4ff, LV_ALIGN_TOP_LEFT, 12, 72);
    lv_obj_set_width(g_toast_net, 260);
    lv_label_set_long_mode(g_toast_net, LV_LABEL_LONG_DOT);
    lv_obj_clear_flag(g_toast_net, LV_OBJ_FLAG_CLICKABLE);
    /* (d) live date + time, right-aligned */
    g_toast_dt = lv_label_create(g_toast_panel);
    lv_label_set_text(g_toast_dt, "");
    lv_obj_set_style_text_font(g_toast_dt, FONT_CJK, 0);
    lv_obj_set_style_text_color(g_toast_dt, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_text_align(g_toast_dt, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_align(g_toast_dt, LV_ALIGN_TOP_RIGHT, -12, 72);
    lv_obj_clear_flag(g_toast_dt, LV_OBJ_FLAG_CLICKABLE);
    /* hint line -- v2.9: shortened (the network line now shares row 2,
     * see toast_apply_layout). */
    g_toast_hint = mk_label(g_toast_panel, "上滑或点空白处收起", FONT_CJK, 0x888888, LV_ALIGN_TOP_LEFT, 284, 72);
    lv_obj_clear_flag(g_toast_hint, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_add_flag(g_toast_panel, LV_OBJ_FLAG_HIDDEN);
    g_toast_open = 0;

    /* Attach the gesture handler to every screen that has no press
     * handler of its own. scr_time / scr_menu call
     * toast_gesture_event() from their own handlers. (v2.2: scr_nes
     * is attached too -- the game LIST screen; the old exclusion +
     * show-guard were the reason the toast never opened there.) */
    lv_obj_t *screens[] = { scr_boot, scr_conn, scr_net, scr_wp, scr_comms, scr_dev, scr_clock, scr_nes, scr_chat, scr_wx, scr_games, scr_gomoku, scr_sudoku, scr_audio, scr_rec, scr_mp3 };
    for (size_t i = 0; i < sizeof(screens) / sizeof(screens[0]); i++) {
        if (!screens[i]) continue;
        lv_obj_add_event_cb(screens[i], toast_gesture_event, LV_EVENT_PRESSED, NULL);
        lv_obj_add_event_cb(screens[i], toast_gesture_event, LV_EVENT_PRESSING, NULL);
        lv_obj_add_event_cb(screens[i], toast_gesture_event, LV_EVENT_RELEASED, NULL);
    }
    /* v2.3: place everything for the loaded orientation (the
     * creation positions above are landscape placeholders). */
    toast_apply_layout();
    toast_tick();
}
