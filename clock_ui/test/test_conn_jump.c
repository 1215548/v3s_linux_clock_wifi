/* Host test for v2.1 conn-screen auto-jump (ui_poll.c + wifi.c) --
 * real LVGL 8.3, no fbdev/evdev/board, no wifi hardware.
 * Checks:
 *  - scr_conn has NO "进入菜单" button and NO screenshot button
 *  - success (wifi_sm_force_done(1)) jumps to scr_time immediately
 *  - timeout (wifi_sm_force_done(0)) keeps the timeout reason visible
 *    for 2s, then jumps to scr_time
 * Build: gcc -O1 -g -I. -Isrc test/test_conn_jump.c $(ls src/*.c | grep -v main.c)
 *        $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c
 *        lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm
 * Exit 0 = all checks pass. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "common.h"
#include "wifi.h"

static int failures = 0;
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
static void pump(int n)
{
    for (int i = 0; i < n; i++) { lv_tick_inc(5); lv_timer_handler(); usleep(1000); }
}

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

    ui_config_load();
    build_boot(); build_conn(); build_time(); build_menu();
    build_net(); build_wp(); build_comms(); build_nes();
    build_dev(); build_clock();
    toast_init();

    /* --- no 进入菜单 button, no screenshot button on scr_conn --- */
    int found_menu = 0, found_shot = 0;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(scr_conn); i++) {
        lv_obj_t *c = lv_obj_get_child(scr_conn, i);
        lv_area_t a; lv_obj_get_coords(c, &a);
        if (a.x1 == 300 && a.y1 == 400) found_menu = 1;
        if (a.x1 == 700 && a.y1 == 8) found_shot = 1;
        if (lv_obj_check_type(c, &lv_btn_class)) {
            lv_obj_t *l = lv_obj_get_child(c, 0);
            if (l && lv_obj_check_type(l, &lv_label_class)) {
                const char *t = lv_label_get_text(l);
                if (t && strcmp(t, "进入菜单") == 0) found_menu = 1;
                if (t && strcmp(t, "截图") == 0) found_shot = 1;
            }
        }
    }
    CHECK(!found_menu, "v2.1: no '进入菜单' button on the conn screen");
    CHECK(!found_shot, "v2.1: no screenshot button on the conn screen (700,8)");

    /* --- success path: immediate jump --- */
    lv_scr_load(scr_conn);
    pump(5);
    CHECK(lv_scr_act() == scr_conn, "on scr_conn before the SM finishes");
    wifi_sm_force_done(1);
    ui_poll_cb(NULL); ui_poll_cb(NULL); pump(5);   /* first poll call is a no-op (boot_started) */
    CHECK(lv_scr_act() == scr_time, "success: auto-jump to scr_time immediately");

    /* --- timeout path: reason visible 2s, then jump --- */
    lv_scr_load(scr_conn);
    pump(5);
    set_status("连接失败（测试超时）");
    wifi_sm_force_done(0);
    ui_poll_cb(NULL); ui_poll_cb(NULL); pump(5);
    CHECK(lv_scr_act() == scr_conn, "timeout: still on scr_conn right after DONE");
    CHECK(strstr(lv_label_get_text(g_conn_status), "连接失败") != NULL,
          "timeout: the failure reason is shown on the conn screen");
    sleep(1);
    ui_poll_cb(NULL); pump(5);
    CHECK(lv_scr_act() == scr_conn, "timeout: still on scr_conn after 1s");
    sleep(2);   /* past the 2s deadline */
    ui_poll_cb(NULL); pump(5);
    CHECK(lv_scr_act() == scr_time, "timeout: auto-jump to scr_time after 2s");

    printf(failures ? "CONN TEST: %d FAILURES\n" : "CONN TEST: all checks passed\n", failures);
    return failures ? 1 : 0;
}
