/* Host test for v2.7 -- the "AI 对话" ring-menu item + chat screen.
 * Real LVGL 8.3 + fake pointer indev, no board, no real API key.
 *
 * Modes (argv[1]):
 *   nokey  -- no CHAT_API_KEY in env, no chat.conf: send must show
 *             未设 API Key, and the keyboard must hide after send.
 *   mock   -- CHAT_API_KEY + CHAT_BASE_URL point at the mock server
 *             (test/mock_server.py from the v3s_chat tree, started by
 *             test/run_asan.sh on 127.0.0.1:18765): 4 rounds of send,
 *             history must keep only the last 3 rounds (round1 gone).
 * Both modes check, before any send:
 *   - the menu has 11 cards in the right order (angle i*360/11+74 deg,
 *     the v2.17 initial rotation; item 6 still sits on top)
 *   - the centre disk shows AI 对话 (item 6 sits exactly on top)
 *   - tapping the AI 对话 card loads the chat screen
 *   - the chat screen has the standard top bar (title AI 对话) and a
 *     返回菜单 button at (607,122) (v2.9: beside the narrowed history
 *     box, not bottom-right), which returns to the menu
 *   - tapping the input shows the on-screen keyboard
 * Build: see test/run_asan.sh (host libcurl, since src/*.c now includes
 *        chat.c). Run from the tree root, under unshare tmpfs /data
 *        (so no host /data/chat.conf can leak in).
 * Exit 0 = all checks pass. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <math.h>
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

static const char *menu_names[11] = {
    "网络设置", "壁纸设置", "系统说明", "Nes游戏", "设备详情", "时间设置", "AI 对话", "天气", "益智游戏", "音频设置", "返回首页",
};

/* centre of card i, found by its label text (child order changes:
 * ring_layout() move_foreground()s the near-top cards) */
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

/* --- chat-screen widgets, found by walking scr_chat's children --- */
static lv_obj_t *find_kb(void)
{
    for (uint32_t k = 0; k < lv_obj_get_child_cnt(scr_chat); k++) {
        lv_obj_t *c = lv_obj_get_child(scr_chat, k);
        if (lv_obj_check_type(c, &lv_keyboard_class)) return c;
    }
    return NULL;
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
static int kb_visible(void)
{
    lv_obj_t *kb = find_kb();
    return kb && !lv_obj_has_flag(kb, LV_OBJ_FLAG_HIDDEN);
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

int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "nokey";
    int is_mock = strcmp(mode, "mock") == 0;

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

    /* --- menu: 11 cards in the right order (angle i*360/11+74 at the
     * initial +74 deg rotation) --- */
    int order_ok = 1;
    for (int i = 0; i < 11; i++) {
        int x, y; card_centre(i, &x, &y);
        if (x < 0) { printf("  card %d (%s) not found\n", i, menu_names[i]); order_ok = 0; continue; }
        double ang = atan2((double)(y - 258), (double)(x - 400)) * 180.0 / 3.14159265;
        if (ang < 0) ang += 360.0;
        double want = i * 360.0 / 11.0 + 74.0, d = ang - want;
        if (d > 180) d -= 360; if (d < -180) d += 360;
        if (d < -2 || d > 2) {
            printf("  card %d (%s) at angle %.1f, want %.1f\n", i, menu_names[i], ang, want);
            order_ok = 0;
        }
    }
    CHECK(order_ok, "menu has 11 cards in order (网络设置..AI 对话..天气..益智游戏..音频设置..返回首页, 360/11 deg apart)");

    /* --- centre disk shows AI 对话 (item 6 on top: 6*360/11+74 = 270.36) --- */
    lv_obj_t *centre = NULL;
    for (uint32_t k = 0; k < lv_obj_get_child_cnt(scr_menu); k++) {
        lv_obj_t *c = lv_obj_get_child(scr_menu, k);
        lv_area_t ar; lv_obj_get_coords(c, &ar);
        if (lv_area_get_width(&ar) == 160 && lv_area_get_height(&ar) == 90) centre = c;
    }
    lv_obj_t *name_lbl = centre ? lv_obj_get_child(centre, 0) : NULL;
    CHECK(name_lbl != NULL && strcmp(lv_label_get_text(name_lbl), "AI 对话") == 0,
          "centre disk shows AI 对话 (item 6 on top)");

    /* --- tap the AI 对话 card loads the chat screen --- */
    int cx, cy; card_centre(6, &cx, &cy);
    CHECK(cx >= 0, "AI 对话 card found on the ring");
    tap(cx, cy);
    CHECK(lv_scr_act() == scr_chat, "tap on AI 对话 card opens the chat screen");

    /* --- standard top bar + bottom-right back button --- */
    int has_title = 0;
    for (uint32_t k = 0; k < lv_obj_get_child_cnt(scr_chat); k++) {
        lv_obj_t *c = lv_obj_get_child(scr_chat, k);
        if (lv_obj_check_type(c, &lv_label_class)) continue; /* status */
        for (uint32_t j = 0; j < lv_obj_get_child_cnt(c); j++) {
            lv_obj_t *g = lv_obj_get_child(c, j);
            if (lv_obj_check_type(g, &lv_label_class) &&
                strcmp(lv_label_get_text(g), "AI 对话") == 0) has_title = 1;
        }
    }
    CHECK(has_title, "chat screen top bar shows title AI 对话");
    lv_obj_t *back = find_btn_by_label("返回菜单");
    int back_ok = 0;
    if (back) {
        lv_area_t ar; lv_obj_get_coords(back, &ar);
        back_ok = (ar.x1 == 607 && ar.y1 == 122);
    }
    CHECK(back_ok, "chat screen back button is at (607,122) beside the history box (v2.10)");

    /* --- tap the input: keyboard shows --- */
    lv_obj_t *ta_in = find_textarea_by_width(581);
    lv_obj_t *ta_h = find_textarea_by_width(508);
    CHECK(ta_in != NULL && ta_h != NULL, "chat screen has input (581) + history (508) textareas (v2.10)");
    CHECK(find_kb() != NULL, "chat screen has a keyboard");
    CHECK(!kb_visible(), "keyboard hidden before input focus");
    if (ta_in) tap(302, 254);   /* centre of the input box (v2.10: y 232+22) */
    CHECK(kb_visible(), "keyboard shows on input focus");

    /* --- send --- */
    lv_obj_t *send = find_btn_by_label("发送");
    CHECK(send != NULL, "chat screen has a 发送 button");
    if (!is_mock) {
        /* nokey: type a question, send, expect 未设 API Key + kb hidden */
        if (ta_in) lv_textarea_set_text(ta_in, "你好");
        if (send) tap(672, 254);   /* centre of 发送 (v2.10: y 232+22) */
        CHECK(!kb_visible(), "keyboard hides after send (nokey)");
        {
            /* 无 Key 时的状态是全句“未设 API Key：先在 /data/chat.conf 填 api_key”，
             * 只比前缀（见 ui_chat.c send_question）。 */
            char msg[200];
            snprintf(msg, sizeof(msg), "send with no key shows 未设 API Key status (got: '%s')", status_text());
            CHECK(strncmp(status_text(), "未设 API Key", strlen("未设 API Key")) == 0, msg);
        }
    } else {
        /* mock: 4 rounds, history must keep only the last 3 */
        const char *qs[4] = {"round1", "round2", "round3", "round4"};
        for (int r = 0; r < 4; r++) {
            if (ta_in) lv_textarea_set_text(ta_in, qs[r]);
            if (send) tap(672, 254);
            char want[64];
            snprintf(want, sizeof(want), "> %s", qs[r]);   /* v2.10: "> " = 我发的 */
            int got = wait_hist_contains(want);
            char msg[128];
            snprintf(msg, sizeof(msg), "round %d reply arrives (history has '%s')", r + 1, want);
            CHECK(got, msg);
            if (!got) break;
            CHECK(strstr(hist_text(), "测试回复") != NULL, "reply text decodes (测试回复 in history)");
            CHECK(strstr(hist_text(), "< 你好，我是测试回复") != NULL,
                  "AI reply line prefixed '< ' (v2.9)");
            CHECK(!kb_visible(), "keyboard hides after send (mock)");
        }
        const char *h = hist_text();
        CHECK(strstr(h, "round1") == NULL, "history trimmed: round1 gone after 4 rounds");
        CHECK(strstr(h, "round2") != NULL, "history keeps round2");
        CHECK(strstr(h, "round3") != NULL, "history keeps round3");
        CHECK(strstr(h, "round4") != NULL, "history keeps round4");
        {
            char msg[160];
            snprintf(msg, sizeof(msg), "status back to 就绪 after replies (got: '%s')", status_text());
            CHECK(strcmp(status_text(), "就绪") == 0, msg);
        }
    }

    /* --- back returns to the menu --- */
    if (back) tap(672, 142);   /* centre of 返回菜单 at (607,122) 130x40 (v2.9) */
    CHECK(lv_scr_act() == scr_menu, "back button returns to the menu");

    printf(failures ? "CHAT MENU TEST (%s): %d FAILURES\n" : "CHAT MENU TEST (%s): all checks passed\n",
           mode, failures);
    return failures ? 1 : 0;
}
