/* Host test for v1.9.1 password-field/keyboard fix -- proves, with the real
 * LVGL 8.3 indev code, that:
 *   - tapping the password field opens the keyboard AND moves the whole
 *     password form above it (field, show/hide toggle and Connect button
 *     all end above y=300, the keyboard top);
 *   - the "显示/隐藏" toggle flips password mode and its label, and the
 *     keyboard stays open + the form stays up after peeking (the toggle
 *     tap defocuses the textarea first -- LVGL sends DEFOCUSED on press,
 *     CLICKED on release -- so the handler must re-open);
 *   - keyboard READY (the tick key) and tapping elsewhere close the
 *     keyboard and restore the v1.9 closed layout.
 * No fbdev/evdev/board needed: dummy display + fake pointer indev.
 * Build: gcc -I. -Isrc test/test_net_kb.c src/common.c src/dbg.c src/wifi.c
 *        src/net.c src/wallpaper.c src/nes.c src/screenshot.c src/touch_cal.c
 *        src/ui_*.c <lvgl sources> lv_font_gb2312_16.c lv_font_gb2312_28.c
 *        -lpthread -lm
 * Exit 0 = all checks pass. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "common.h"

static int failures = 0;
#define CHECK(cond, msg) do { \
    if (cond) printf("PASS: %s\n", msg); \
    else { printf("FAIL: %s\n", msg); failures++; } \
} while (0)

static lv_color_t buf1[800 * 100];
/* host stub: real evdev.c is excluded from host builds (see test_main.c) */
bool evdev_read(lv_indev_drv_t *drv, lv_indev_data_t *data) { (void)drv; (void)data; return false; }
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
static void pump(int n)
{
    for (int i = 0; i < n; i++) { lv_tick_inc(5); lv_timer_handler(); usleep(1000); }
}
static void tap(int x, int y)
{
    stage_pt.x = x; stage_pt.y = y;
    stage_state = LV_INDEV_STATE_PR; pump(10);
    stage_state = LV_INDEV_STATE_REL; pump(10);
}

/* find a direct child of scr_net whose top-left corner matches (x, y) */
static lv_obj_t *child_at(lv_obj_t *par, int x, int y)
{
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(par); i++) {
        lv_obj_t *c = lv_obj_get_child(par, i);
        lv_area_t a; lv_obj_get_coords(c, &a);
        if (a.x1 == x && a.y1 == y) return c;
    }
    return NULL;
}
static int y2_of(lv_obj_t *o) { lv_area_t a; lv_obj_get_coords(o, &a); return a.y2; }
static int h_of(lv_obj_t *o) { lv_area_t a; lv_obj_get_coords(o, &a); return a.y2 - a.y1 + 1; }

int main(void)
{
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

    scr_menu = lv_obj_create(NULL);
    build_net();
    lv_scr_load(scr_net);
    pump(5);

    lv_obj_t *conn = child_at(scr_net, 500, 356);
    lv_obj_t *show = child_at(scr_net, 420, 356);
    CHECK(conn != NULL, "closed: Connect button found at (500,356)");
    CHECK(show != NULL, "closed: show/hide toggle found at (420,356)");
    CHECK(lv_obj_has_flag(g_pass_kb, LV_OBJ_FLAG_HIDDEN), "closed: keyboard hidden initially");
    CHECK(y2_of(g_pass_ta) == 403, "closed: password field ends at y=403");
    CHECK(y2_of(conn) == 403, "closed: Connect button ends at y=403");
    CHECK(h_of(g_net_list) == 170, "closed: scan list height 170");
    CHECK(lv_textarea_get_password_mode(g_pass_ta), "closed: password masked by default");

    /* --- tap the password field: keyboard opens, form moves above it --- */
    tap(260, 380);  /* centre of the password field */
    CHECK(!lv_obj_has_flag(g_pass_kb, LV_OBJ_FLAG_HIDDEN), "open: keyboard visible after tapping field");
    lv_area_t ka; lv_obj_get_coords(g_pass_kb, &ka);
    CHECK(ka.y1 == 300, "open: keyboard top edge at y=300 (180px tall)");
    CHECK(y2_of(g_pass_ta) <= 284, "open: password field ends above keyboard (y2<=284)");
    CHECK(y2_of(conn) <= 284, "open: Connect button ends above keyboard (y2<=284)");
    lv_obj_t *show_open = child_at(scr_net, 400, 240);
    CHECK(show_open != NULL && y2_of(show_open) <= 284, "open: show/hide toggle moved up above keyboard");
    CHECK(h_of(g_net_list) == 56, "open: scan list shrunk to 56px");

    /* --- toggle show/hide: mode flips, label flips, keyboard stays open --- */
    lv_point_t p = {438, 262};
    CHECK(lv_indev_search_obj(scr_net, &p) == show_open, "hit-test (438,262) -> show/hide toggle");
    tap(438, 262);
    CHECK(!lv_textarea_get_password_mode(g_pass_ta), "toggle: password mode OFF after 1st tap (plaintext)");
    lv_obj_t *show_lbl = lv_obj_get_child(show_open, 0);
    CHECK(show_lbl && strcmp(lv_label_get_text(show_lbl), "隐藏") == 0, "toggle: label now '隐藏'");
    CHECK(!lv_obj_has_flag(g_pass_kb, LV_OBJ_FLAG_HIDDEN), "toggle: keyboard still visible after peeking");
    CHECK(y2_of(g_pass_ta) <= 284, "toggle: form still above keyboard after peeking");
    tap(438, 262);
    CHECK(lv_textarea_get_password_mode(g_pass_ta), "toggle: password mode ON again after 2nd tap (masked)");
    CHECK(show_lbl && strcmp(lv_label_get_text(show_lbl), "显示") == 0, "toggle: label back to '显示'");
    CHECK(!lv_obj_has_flag(g_pass_kb, LV_OBJ_FLAG_HIDDEN), "toggle: keyboard still visible after 2nd tap");

    /* --- keyboard READY (tick key): closes keyboard, restores layout --- */
    lv_event_send(g_pass_kb, LV_EVENT_READY, NULL);
    pump(5);
    CHECK(lv_obj_has_flag(g_pass_kb, LV_OBJ_FLAG_HIDDEN), "ready: keyboard hidden after READY");
    CHECK(y2_of(g_pass_ta) == 403, "ready: password field back at y2=403");
    CHECK(y2_of(conn) == 403, "ready: Connect button back at y2=403");
    CHECK(h_of(g_net_list) == 170, "ready: scan list back to 170px");

    /* --- open again, then tap empty area: defocus closes + restores --- */
    tap(260, 380);
    CHECK(!lv_obj_has_flag(g_pass_kb, LV_OBJ_FLAG_HIDDEN), "reopen: keyboard visible again");
    tap(750, 120);  /* empty screen area, above the keyboard */
    pump(5);
    CHECK(lv_obj_has_flag(g_pass_kb, LV_OBJ_FLAG_HIDDEN), "defocus: keyboard hidden after tapping elsewhere");
    CHECK(y2_of(g_pass_ta) == 403, "defocus: password field back at y2=403");
    CHECK(h_of(g_net_list) == 170, "defocus: scan list back to 170px");

    /* --- v1.9.2 Fix 1: select a hotspot, the password label must NOT
     * carry the SSID and the password field must be empty ---
     * (v1.9.1 wrote "密码（iPhone 13）：" -- ~152px wide, reaching into
     * the field at x=110, so "(iPhon" showed inside the field.) */
    lv_obj_t *row = lv_list_add_btn(g_net_list, NULL, "iPhone 13");
    lv_obj_t *row_lb = lv_obj_get_child(row, 0);
    if (row_lb) lv_obj_set_style_text_font(row_lb, FONT_CJK, 0);
    /* same as the real scan path in ui_poll.c: rows get net_list_btn_cb */
    lv_obj_add_event_cb(row, net_list_btn_cb, LV_EVENT_CLICKED, NULL);
    pump(5);
    lv_area_t ra; lv_obj_get_coords(row, &ra);
    tap((ra.x1 + ra.x2) / 2, (ra.y1 + ra.y2) / 2);
    pump(5);
    /* find the password label: direct child of scr_net at (20,366) */
    lv_obj_t *pl = child_at(scr_net, 20, 366);
    CHECK(pl != NULL, "v1.9.2: password label found at (20,366)");
    if (pl) {
        const char *t = lv_label_get_text(pl);
        CHECK(strcmp(t, "密码：") == 0, "v1.9.2: password label is exactly '密码：' (no SSID)");
        lv_area_t pa; lv_obj_get_coords(pl, &pa);
        CHECK(pa.x2 < 110, "v1.9.2: password label ends before the field (x2<110)");
    }
    CHECK(lv_textarea_get_text(g_pass_ta)[0] == '\0', "v1.9.2: password field empty after selecting hotspot");
    CHECK(strstr(lv_label_get_text(g_pass_ssid_label), "iPhone 13") != NULL,
          "v1.9.2: SSID still shown in the '已选热点' line above");

    /* --- v1.9.3 Issue 2: tapping 扫描热点 / 重启网络模块 empties the
     * SSID list FIRST (before the slow driver restart + scan); an empty
     * scan result shows "未扫描到热点", never the stale list.
     * (ui_poll_cb is the 200ms timer callback; call it twice -- the
     * first call only flips its boot_started flag.) */
    pthread_mutex_lock(&g_lock);
    snprintf(g_scan_list[0], 64, "AAA"); snprintf(g_scan_list[1], 64, "BBB");
    g_scan_n = 2; g_scan_done = 1;
    pthread_mutex_unlock(&g_lock);
    ui_poll_cb(NULL); ui_poll_cb(NULL); pump(5);
    CHECK(lv_obj_get_child_cnt(g_net_list) == 2, "v1.9.3: seeded scan shows 2 rows");
    tap(100, 122);   /* centre of the 扫描热点 button (20,100,160x44) */
    CHECK(lv_obj_get_child_cnt(g_net_list) == 0, "v1.9.3: tapping scan empties the list at once");
    CHECK(g_scan_n == 0, "v1.9.3: g_scan_n cleared at tap time");
    CHECK(g_sel_ssid[0] == '\0', "v1.9.3: selection cleared at tap time");
    /* the host scan thread fails fast (no wlan0) -- wait for it so it
     * cannot touch state at exit; on the board this takes ~10s. */
    { int waited = 0; while (g_worker_busy && waited < 40) { sleep(1); waited++; } }
    CHECK(!g_worker_busy, "v1.9.3: scan thread finished");
    /* empty scan result -> "未扫描到热点", list stays empty */
    pthread_mutex_lock(&g_lock); g_scan_n = 0; g_scan_done = 1; pthread_mutex_unlock(&g_lock);
    ui_poll_cb(NULL); pump(5);
    CHECK(strcmp(lv_label_get_text(g_net_status), "未扫描到热点") == 0, "v1.9.3: empty scan shows 未扫描到热点");
    CHECK(lv_obj_get_child_cnt(g_net_list) == 0, "v1.9.3: empty scan leaves the list empty");
    /* same for 重启网络模块 (200,100,200x44): seed a row, tap, list gone */
    pthread_mutex_lock(&g_lock);
    snprintf(g_scan_list[0], 64, "CCC"); g_scan_n = 1; g_scan_done = 1;
    pthread_mutex_unlock(&g_lock);
    ui_poll_cb(NULL); pump(5);
    CHECK(lv_obj_get_child_cnt(g_net_list) == 1, "v1.9.3: re-seeded scan shows 1 row");
    tap(300, 122);   /* centre of the 重启网络模块 button */
    CHECK(lv_obj_get_child_cnt(g_net_list) == 0, "v1.9.3: tapping restart empties the list at once");
    { int waited = 0; while (g_worker_busy && waited < 40) { sleep(1); waited++; } }
    CHECK(!g_worker_busy, "v1.9.3: restart thread finished");

    printf(failures ? "NET-KB TEST: %d FAILURES\n" : "NET-KB TEST: all checks passed\n", failures);
    return failures ? 1 : 0;
}
