/* ui_conn.c -- v2.1: the "进入菜单" button is GONE (user 2026-12-01).
 * The connection screen auto-jumps to scr_time when the WiFi state
 * machine finishes: immediately on success, 2s after a timeout (the
 * timeout reason stays visible for those 2s; WiFi/driver are already
 * off by then, as in v1.6). See the scr_conn branch in ui_poll_cb.
 * The per-screen 截图 button is gone too (screenshots live in the
 * global toast now). */
#include "common.h"
#include "wifi.h"


void build_conn(void)
{
    scr_conn = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr_conn, lv_color_hex(0x101418), 0);
    mk_label(scr_conn, "正在联网", FONT_MID, 0x00d4ff, LV_ALIGN_TOP_MID, 0, 16);
    g_conn_status = mk_label(scr_conn, "正在连接 ssid: ...", FONT_CJK, 0xffffff, LV_ALIGN_TOP_LEFT, 20, 70);
    /* 日志区（英文） */
    lv_obj_t *logbox = lv_obj_create(scr_conn);
    lv_obj_set_size(logbox, 760, 260);
    lv_obj_align(logbox, LV_ALIGN_TOP_LEFT, 20, 110);
    lv_obj_set_style_bg_color(logbox, lv_color_hex(0x000000), 0);
    g_conn_log = lv_label_create(logbox);
    lv_label_set_text(g_conn_log, "");
    lv_obj_set_style_text_font(g_conn_log, FONT_SML, 0);
    lv_obj_set_style_text_color(g_conn_log, lv_color_hex(0x00ff88), 0);
    lv_label_set_long_mode(g_conn_log, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(g_conn_log, 730);
}
