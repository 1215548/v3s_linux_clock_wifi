/* ui_net.c -- v1.9.2: password label no longer carries the SSID.
 * v1.9.1 bug (board report 2026-11-30 21:11, screenshot_20261130_211153.bmp):
 * the password row label was "密码（<ssid>）：" -- at 16px that is ~152px
 * wide, from x=20 to x~172, while the password field starts at x=110, so
 * the "(iPhon" part of the SSID showed inside/against the left edge of
 * the password field. Fix: the label is just "密码：" (width-capped at
 * 80px so it can never reach the field); the selected SSID stays visible
 * only in the line above ("已选热点：<ssid>，请输入密码"). The password
 * field itself is always empty on selection -- only the user's own typed
 * characters ever appear in it (dots by default, plaintext on toggle).
 * v1.9.1 layout kept unchanged: keyboard opens -> form moves above it. */
#include "common.h"
#include "screenshot.h"
#include "wifi.h"
#include "mode_sm.h"


lv_obj_t *g_net_sel_btn = NULL;   /* v1.9: currently selected (blue) list row */
/* v2.0.1: action buttons, saved so net_sync_switch_ui() can grey them
 * while a mode switch runs. */
static lv_obj_t *g_net_scan_btn = NULL;
static lv_obj_t *g_net_restart_btn = NULL;
static lv_obj_t *g_net_pass_label = NULL; /* "密码（<ssid>）：" */
static lv_obj_t *g_net_conn_btn = NULL;   /* v1.9.1: "连接" button (moved with the form) */
static lv_obj_t *g_net_show_btn = NULL;   /* v1.9.1: show/hide password toggle */
static lv_obj_t *g_net_show_label = NULL; /* label inside the toggle button */
static lv_obj_t *g_net_hint_label = NULL; /* v1.9.1: bottom hint line (hidden while kb open) */
static bool g_net_kb_open = false;        /* v1.9.1: keyboard-open layout active */
static bool g_net_kb_was_open = false;    /* v1.9.1: kb was open when focus was lost
                                             (set by DEFOCUSED, consumed by the
                                             show/hide toggle -- see below) */

/* v1.9.1: keyboard geometry, measured from the board screenshot
 * (screenshot_20261130_190859.bmp, 800x480): the LVGL keyboard is 180px
 * tall, bottom-aligned, so it covers y=300..480. The open layout below
 * keeps every interactive element at y <= 284. If a future LVGL/keyboard
 * change alters the keyboard height, adjust the open-layout Y values. */
static void net_layout_kb(bool open)
{
    g_net_kb_open = open;
    if (open) {
        /* shrink the scan list, move the form above the keyboard.
         * v2.1: list is 600 wide, centred (x=100) -- same as the
         * closed layout below. */
        lv_obj_set_size(g_net_list, 600, 56);
        lv_obj_align(g_net_list, LV_ALIGN_TOP_LEFT, 100, 152);
        lv_obj_align(g_pass_ssid_label, LV_ALIGN_TOP_LEFT, 20, 214);
        lv_obj_align(g_net_pass_label, LV_ALIGN_TOP_LEFT, 20, 246);
        lv_obj_set_size(g_pass_ta, 280, 44);
        lv_obj_align(g_pass_ta, LV_ALIGN_TOP_LEFT, 110, 240);
        lv_obj_set_size(g_net_show_btn, 76, 44);
        lv_obj_align(g_net_show_btn, LV_ALIGN_TOP_LEFT, 400, 240);
        lv_obj_set_size(g_net_conn_btn, 150, 44);
        lv_obj_align(g_net_conn_btn, LV_ALIGN_TOP_LEFT, 490, 240);
        lv_obj_add_flag(g_net_hint_label, LV_OBJ_FLAG_HIDDEN);
    } else {
        /* v1.9 original layout. v2.1: list 760 -> 600 wide, centred
         * (x=100); height stays 170. The password row below keeps its
         * left-aligned positions (x=110..640), which still sit under
         * the centred list. */
        lv_obj_set_size(g_net_list, 600, 170);
        lv_obj_align(g_net_list, LV_ALIGN_TOP_LEFT, 100, 152);
        lv_obj_align(g_pass_ssid_label, LV_ALIGN_TOP_LEFT, 20, 330);
        lv_obj_align(g_net_pass_label, LV_ALIGN_TOP_LEFT, 20, 366);
        lv_obj_set_size(g_pass_ta, 300, 48);
        lv_obj_align(g_pass_ta, LV_ALIGN_TOP_LEFT, 110, 356);
        lv_obj_set_size(g_net_show_btn, 70, 48);
        lv_obj_align(g_net_show_btn, LV_ALIGN_TOP_LEFT, 420, 356);
        lv_obj_set_size(g_net_conn_btn, 140, 48);
        lv_obj_align(g_net_conn_btn, LV_ALIGN_TOP_LEFT, 500, 356);
        lv_obj_clear_flag(g_net_hint_label, LV_OBJ_FLAG_HIDDEN);
    }
}

/* v2.0.1: reflect the switch state on the buttons (same pattern as
 * wp_sync_switch_ui). The click callbacks below still guard with
 * mode_sm_active(), so a tap during a switch only shows
 * "正在切换，请稍候" instead of silently doing nothing. */
void net_sync_switch_ui(void)
{
    if (!g_net_scan_btn) return;
    int sw = mode_sm_active();
    lv_obj_t *btns[] = {g_net_scan_btn, g_net_restart_btn, g_net_conn_btn};
    for (int i = 0; i < 3; i++) {
        if (!btns[i]) continue;
        if (sw) lv_obj_add_state(btns[i], LV_STATE_DISABLED);
        else lv_obj_clear_state(btns[i], LV_STATE_DISABLED);
    }
}

/* v2.0.1: shared guard for scan / restart / connect. Returns 1 if the
 * button may proceed, 0 if it must not (status line already explains why
 * -- never a silent ignore, never a bare "正忙，请稍等").
 * A stuck busy flag from a dead switch can no longer block these: the
 * mode switch runs on the main thread and clears busy on every exit
 * path, and the 90s worker-busy watchdog force-clears a wedged worker. */
static int net_guard(void)
{
    if (mode_sm_active()) { set_status("正在切换，请稍候"); return 0; }
    if (mode_sm_is_ap()) { set_status("当前是网页上传热点模式，先点“退出上传”回 WiFi"); return 0; }
    pthread_mutex_lock(&g_lock);
    if (g_worker_busy) { pthread_mutex_unlock(&g_lock); set_status("后台任务进行中（扫描/连接/下载），请稍等"); return 0; }
    pthread_mutex_unlock(&g_lock);
    return 1;
}
/* v1.9.3: empty the SSID list FIRST when the user taps 扫描热点 or
 * 重启网络模块 -- the old list stayed visible during the (slow) driver
 * restart + scan and showed stale results. Runs on the UI thread, so
 * it may touch LVGL objects directly. */
static void net_clear_scan_list(void)
{
    pthread_mutex_lock(&g_lock);
    g_scan_n = 0; g_scan_done = 0;
    pthread_mutex_unlock(&g_lock);
    lv_obj_clean(g_net_list);
    g_net_sel_btn = NULL; g_sel_ssid[0] = 0;
    lv_label_set_text(g_pass_ssid_label, "请先点上方热点");
    lv_textarea_set_text(g_pass_ta, "");
}

void scan_btn_cb(lv_event_t *e)
{
    (void)e;
    if (!net_guard()) return;
    net_clear_scan_list();   /* v1.9.3: old SSIDs gone before the scan starts */
    set_status("正在扫描热点...");
    run_thread(scan_thread);
}

void net_list_btn_cb(lv_event_t *e)
{
    lv_obj_t *btn = lv_event_get_target(e);
    lv_obj_t *l = lv_obj_get_child(btn, 0);
    const char *t = lv_label_get_text(l);
    /* clear the old selection, highlight the new one blue */
    if (g_net_sel_btn && g_net_sel_btn != btn) {
        lv_obj_set_style_bg_color(g_net_sel_btn, lv_color_hex(0x2e3436), 0);
    }
    g_net_sel_btn = btn;
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x1a5fb4), 0);
    snprintf(g_sel_ssid, sizeof(g_sel_ssid), "%s", t);
    char b[128]; snprintf(b, sizeof(b), "已选热点：%s，请输入密码", g_sel_ssid);
    lv_label_set_text(g_pass_ssid_label, b);
    /* v1.9.2: the password label is just "密码：" -- NEVER put the SSID
     * in it. v1.9.1 wrote "密码（<ssid>）：" here, and at 16px that is
     * ~152px wide (x=20..172) while the field starts at x=110, so the
     * "(iPhon" part of "iPhone 13" showed inside the field's left edge
     * (board screenshot 2026-11-30 21:11). SSID stays in the line above. */
    lv_label_set_text(g_net_pass_label, "密码：");
    lv_textarea_set_text(g_pass_ta, "");
    /* v1.9: do NOT pop the keyboard here -- it would cover the Connect
     * button. It appears when the password field itself is tapped. */
    set_status(b);
}

void connect_new_btn_cb(lv_event_t *e)
{
    (void)e;
    if (!g_sel_ssid[0]) { set_status("请先在列表里点一个热点"); return; }
    if (!net_guard()) return;
    pthread_mutex_lock(&g_lock);
    snprintf(g_new_ssid, sizeof(g_new_ssid), "%s", g_sel_ssid);
    snprintf(g_new_pass, sizeof(g_new_pass), "%s", lv_textarea_get_text(g_pass_ta));
    pthread_mutex_unlock(&g_lock);
    set_status("正在连接新热点...");
    lv_obj_add_flag(g_pass_kb, LV_OBJ_FLAG_HIDDEN);
    g_net_kb_was_open = false;
    net_layout_kb(false);  /* v1.9.1: restore the closed layout */
    run_thread(connect_new_thread);
}
void restart_wifi_btn_cb(lv_event_t *e)
{
    (void)e;
    if (!net_guard()) return;
    net_clear_scan_list();   /* v1.9.3: the restart drops the link, the old list is stale */
    set_status("正在重启网络模块...");
    run_thread(restart_wifi_thread);
}
void kb_ready_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_READY) {
        lv_obj_add_flag(g_pass_kb, LV_OBJ_FLAG_HIDDEN);
        g_net_kb_was_open = false;
        net_layout_kb(false);  /* v1.9.1: keyboard closed -> restore layout */
    }
}
/* v1.9.1: keyboard only when the password field is tapped; while it is
 * open the form moves above it. Tapping elsewhere defocuses the field and
 * closes the keyboard + restores the layout. */
void pass_ta_focus_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_FOCUSED) {
        lv_obj_clear_flag(g_pass_kb, LV_OBJ_FLAG_HIDDEN);
        net_layout_kb(true);
    } else if (code == LV_EVENT_DEFOCUSED) {
        /* record that the keyboard was open BEFORE closing: the show/hide
         * toggle is itself a button, so tapping it defocuses the textarea
         * (LVGL sends DEFOCUSED on press, CLICKED on release) -- the
         * toggle handler uses this flag to re-open the keyboard. */
        g_net_kb_was_open = g_net_kb_open;
        lv_obj_add_flag(g_pass_kb, LV_OBJ_FLAG_HIDDEN);
        net_layout_kb(false);
    }
}
/* v1.9.1: show/hide password toggle. Tapping it defocuses the textarea
 * first (LVGL: DEFOCUSED on press, CLICKED on release), which closes the
 * keyboard + restores the layout -- so this handler re-opens both when the
 * keyboard was open at the tap, and the user can keep typing after peeking
 * at the password. When the keyboard was already closed, it just flips. */
void pass_show_btn_cb(lv_event_t *e)
{
    (void)e;
    bool show = lv_textarea_get_password_mode(g_pass_ta);
    lv_textarea_set_password_mode(g_pass_ta, !show);
    lv_label_set_text(g_net_show_label, show ? "隐藏" : "显示");
    bool reopen = g_net_kb_was_open;
    g_net_kb_was_open = false;
    if (reopen) {
        lv_obj_clear_flag(g_pass_kb, LV_OBJ_FLAG_HIDDEN);
        net_layout_kb(true);
    }
}

void build_net(void)
{
    scr_net = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr_net, lv_color_hex(0x101418), 0);
    /* v2.9: the 返回菜单 button moves off the v2.4 bottom-right spot to
     * the 扫描热点 row (y=100, right side, 130x44 like the row's
     * buttons). The password keyboard (y 300..480 while open) used to
     * cover the bottom-right button -- this screen is now the explicit
     * exception to the global bottom-right rule (see mk_topbar_back_at).
     * The top 48px toast strip is untouched (the button is at y=100). */
    mk_topbar_back_at(scr_net, "网络设置", 662, 100, 130, 44);
    g_net_status = mk_label(scr_net, "未连接", FONT_CJK, 0xffffff, LV_ALIGN_TOP_LEFT, 20, 66);
    lv_label_set_long_mode(g_net_status, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(g_net_status, 760);
    g_net_scan_btn = mk_btn(scr_net, "扫描热点", 20, 100, 160, 44, scan_btn_cb, NULL);
    g_net_restart_btn = mk_btn(scr_net, "重启网络模块", 200, 100, 200, 44, restart_wifi_btn_cb, NULL);
    /* scanned list, v2.1: 600 wide, centred (x=100) -- the old 760
     * left the list touching both screen edges. Height stays 170. */
    g_net_list = lv_list_create(scr_net);
    lv_obj_set_size(g_net_list, 600, 170);
    lv_obj_align(g_net_list, LV_ALIGN_TOP_LEFT, 100, 152);
    /* password row below the list */
    g_pass_ssid_label = mk_label(scr_net, "请先点上方热点", FONT_CJK, 0xffffff, LV_ALIGN_TOP_LEFT, 20, 330);
    g_net_pass_label = mk_label(scr_net, "密码：", FONT_CJK, 0xffffff, LV_ALIGN_TOP_LEFT, 20, 366);
    /* v1.9.2: cap the label width so it can never extend into the password
     * field at x=110 (see the header comment -- the v1.9.1 SSID label did). */
    lv_obj_set_width(g_net_pass_label, 80);
    g_pass_ta = lv_textarea_create(scr_net);
    lv_obj_align(g_pass_ta, LV_ALIGN_TOP_LEFT, 110, 356);
    lv_textarea_set_password_mode(g_pass_ta, true);
    lv_textarea_set_one_line(g_pass_ta, true);
    /* v1.9.1: set the size AFTER set_one_line -- one_line forces the
     * height to LV_SIZE_CONTENT (~42px), so sizing before it is lost and
     * the field would be 42px until the first keyboard open/close. */
    lv_obj_set_size(g_pass_ta, 300, 48);
    lv_textarea_set_placeholder_text(g_pass_ta, "password");
    lv_obj_add_event_cb(g_pass_ta, pass_ta_focus_cb, LV_EVENT_FOCUSED, NULL);
    lv_obj_add_event_cb(g_pass_ta, pass_ta_focus_cb, LV_EVENT_DEFOCUSED, NULL);
    /* v1.9.1: show/hide toggle next to the password field */
    g_net_show_btn = mk_btn(scr_net, "显示", 420, 356, 70, 48, pass_show_btn_cb, NULL);
    g_net_show_label = lv_obj_get_child(g_net_show_btn, 0);
    g_net_conn_btn = mk_btn(scr_net, "连接", 500, 356, 140, 48, connect_new_btn_cb, NULL);
    g_net_hint_label = mk_label(scr_net, "点“连接”后请等状态变成“已连接”，再进菜单", FONT_CJK, 0x888888, LV_ALIGN_TOP_LEFT, 20, 420);
    g_pass_kb = lv_keyboard_create(scr_net);
    lv_keyboard_set_textarea(g_pass_kb, g_pass_ta);
    lv_obj_add_event_cb(g_pass_kb, kb_ready_cb, LV_EVENT_ALL, NULL);
    lv_obj_add_flag(g_pass_kb, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_size(g_pass_kb, HOR_RES, 180);
    lv_obj_align(g_pass_kb, LV_ALIGN_BOTTOM_MID, 0, 0);
}
