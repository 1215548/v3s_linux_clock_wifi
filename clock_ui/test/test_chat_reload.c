/* Host test for v2.8 -- the chat config must NOT latch empty.
 *
 * Bug: send_question() loaded the config exactly once, on the first send
 * (g_cfg_loaded flag). If the user filled the API key AFTER that first
 * failed send -- e.g. via the v2.6 web page -- the empty config stayed
 * latched and the chat never worked until the app restarted.
 * Fix (src/ui_chat.c): the config is re-read in ui_chat_show() and
 * re-checked in send_question() while no key is set; once a key is
 * loaded it is kept.
 *
 * Flow (no CHAT_API_KEY / CHAT_BASE_URL in env; no /data/chat.conf --
 * run under unshare tmpfs /data like the nokey run; ./chat.conf lives
 * in a fresh temp dir this test chdirs into):
 *   1. enter AI 对话 with no key anywhere -> status is the no-key text.
 *   2. type + send -> still no-key (send-time re-check finds nothing).
 *   3. write ./chat.conf with api_key + mock base_url, WITHOUT leaving
 *      the screen, send again -> a reply arrives (mock transport).
 *   4. back to the menu, re-enter AI 对话 -> status is 就绪 on show.
 * Build: see test/run_asan.sh (host libcurl, mock server on
 *        127.0.0.1:18765). Exit 0 = all checks pass. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <limits.h>
#include "common.h"
#include "ui_chat.h"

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

/* fake pointer indev: the test stages one point + pressed/released */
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
static void press(int x, int y) { stage_pt.x = x; stage_pt.y = y; stage_state = LV_INDEV_STATE_PR; pump(8); }
static void release(void) { stage_state = LV_INDEV_STATE_REL; pump(8); }
static void tap(int x, int y) { press(x, y); release(); pump(10); }

static const char *menu_names[8] = {
    "网络设置", "壁纸设置", "系统说明", "Nes游戏", "设备详情", "时间设置", "AI 对话", "返回首页",
};

static void card_centre(int i, int *x, int *y)
{
    for (uint32_t k = 0; k < lv_obj_get_child_cnt(scr_menu); k++) {
        lv_obj_t *c = lv_obj_get_child(scr_menu, k);
        lv_area_t ar; lv_obj_get_coords(c, &ar);
        if (lv_area_get_width(&ar) != 100 || lv_area_get_height(&ar) != 52) continue;
        lv_obj_t *lb = lv_obj_get_child(c, 0);
        if (lb && strcmp(lv_label_get_text(lb), menu_names[i]) == 0) {
            *x = (ar.x1 + ar.x2) / 2; *y = (ar.y1 + ar.y2) / 2;
            return;
        }
    }
    *x = -1; *y = -1;
}

static lv_obj_t *find_textarea_by_width(lv_coord_t w)
{
    for (uint32_t k = 0; k < lv_obj_get_child_cnt(scr_chat); k++) {
        lv_obj_t *c = lv_obj_get_child(scr_chat, k);
        if (lv_obj_check_type(c, &lv_textarea_class) && lv_obj_get_width(c) == w) return c;
    }
    return NULL;
}
static lv_obj_t *find_btn_by_label(const char *text)
{
    for (uint32_t k = 0; k < lv_obj_get_child_cnt(scr_chat); k++) {
        lv_obj_t *c = lv_obj_get_child(scr_chat, k);
        if (!lv_obj_check_type(c, &lv_btn_class)) continue;
        lv_obj_t *lb = lv_obj_get_child(c, 0);
        if (lb && strcmp(lv_label_get_text(lb), text) == 0) return c;
    }
    return NULL;
}
/* the status label is the only direct label child of scr_chat */
static lv_obj_t *find_status(void)
{
    for (uint32_t k = 0; k < lv_obj_get_child_cnt(scr_chat); k++) {
        lv_obj_t *c = lv_obj_get_child(scr_chat, k);
        if (lv_obj_check_type(c, &lv_label_class)) return c;
    }
    return NULL;
}
static const char *status_text(void)
{
    lv_obj_t *s = find_status();
    return s ? lv_label_get_text(s) : "(no status label)";
}
static const char *hist_text(void)
{
    lv_obj_t *h = find_textarea_by_width(508);   /* v2.10: history is 508 wide */
    return h ? lv_textarea_get_text(h) : "";
}

/* wait up to ~10 s (pumping LVGL) for needle to appear in the history */
static int wait_hist_contains(const char *needle)
{
    for (int i = 0; i < 200; i++) {
        pump(10);
        if (strstr(hist_text(), needle)) return 1;
    }
    return 0;
}

static int write_conf(const char *body)
{
    FILE *f = fopen("./chat.conf", "w");
    if (!f) return -1;
    fputs(body, f);
    fclose(f);
    return 0;
}

int main(void)
{
    /* ./chat.conf must be fully ours: fresh temp dir, no host file leaks */
    char tmpdir[PATH_MAX];
    snprintf(tmpdir, sizeof(tmpdir), "/tmp/chat_reload_XXXXXX");
    if (!mkdtemp(tmpdir)) { printf("FAIL: mkdtemp\n"); return 1; }
    if (chdir(tmpdir) != 0) { printf("FAIL: chdir to temp dir\n"); return 1; }
    printf("chat.conf dir: %s\n", tmpdir);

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

    /* same build order as main(), plus the chat screen before toast_init */
    build_menu();
    build_net(); build_wp(); build_comms(); build_nes();
    build_dev(); build_clock(); build_time();
    ui_chat_build();
    toast_init();
    lv_scr_load(scr_menu);
    pump(10);

    /* --- 1. enter AI 对话 with no key anywhere -> no-key status --- */
    int cx, cy; card_centre(6, &cx, &cy);
    CHECK(cx >= 0, "AI 对话 card found on the ring");
    tap(cx, cy);
    CHECK(lv_scr_act() == scr_chat, "tap on AI 对话 card opens the chat screen");
    {
        char msg[200];
        snprintf(msg, sizeof(msg), "status on show with no key is 未设 API Key (got: '%s')", status_text());
        CHECK(strncmp(status_text(), "未设 API Key", strlen("未设 API Key")) == 0, msg);
    }

    /* --- 2. send with no key -> still no-key --- */
    lv_obj_t *ta_in = find_textarea_by_width(581);
    lv_obj_t *send = find_btn_by_label("发送");
    CHECK(ta_in != NULL && send != NULL, "chat screen has input + 发送 button");
    if (ta_in) lv_textarea_set_text(ta_in, "你好");
    if (send) tap(672, 254);   /* centre of 发送 (v2.10: y 232+22) */
    {
        char msg[200];
        snprintf(msg, sizeof(msg), "send with no key shows 未设 API Key (got: '%s')", status_text());
        CHECK(strncmp(status_text(), "未设 API Key", strlen("未设 API Key")) == 0, msg);
    }

    /* --- 3. fill the key in ./chat.conf WITHOUT leaving the screen --- */
    CHECK(write_conf("api_key=<redacted>\n"
                     "base_url=http://127.0.0.1:18765/v1\n"
                     "model=mock\n") == 0,
          "write ./chat.conf with api_key + mock base_url");
    if (ta_in) lv_textarea_set_text(ta_in, "你好");
    if (send) tap(672, 254);
    CHECK(wait_hist_contains("测试回复"), "reply arrives after key filled (send-time re-check, no restart)");
    {
        char msg[200];
        snprintf(msg, sizeof(msg), "status back to 就绪 after reply (got: '%s')", status_text());
        CHECK(strcmp(status_text(), "就绪") == 0, msg);
    }

    /* --- 4. leave and re-enter: show-time reload must show 就绪 --- */
    lv_obj_t *back = find_btn_by_label("返回菜单");
    if (back) tap(672, 142);   /* centre of 返回菜单 at (607,122) 130x40 (v2.9) */
    CHECK(lv_scr_act() == scr_menu, "back button returns to the menu");
    card_centre(6, &cx, &cy);
    tap(cx, cy);
    CHECK(lv_scr_act() == scr_chat, "re-enter AI 对话 opens the chat screen");
    {
        char msg[200];
        snprintf(msg, sizeof(msg), "status on re-show with key is 就绪 (got: '%s')", status_text());
        CHECK(strcmp(status_text(), "就绪") == 0, msg);
    }

    printf(failures ? "CHAT RELOAD TEST: %d FAILURES\n" : "CHAT RELOAD TEST: all checks passed\n", failures);
    return failures ? 1 : 0;
}
