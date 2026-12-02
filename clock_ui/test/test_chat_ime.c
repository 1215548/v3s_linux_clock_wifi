/* Host test for v2.10 -- AI 对话 layout + pinyin IME.
 * Real LVGL 8.3 + fake pointer indev, no board, no network.
 *
 * Layout (v2.10, user 2026-12-02: keyboard 160 tall, history 144):
 *  - history textarea (12,60) 508x144 (60..204); 返回菜单 at
 *    (607,122) 130x40 beside the history box, not bottom-right;
 *    返回菜单/清空/发送 share left edge x=607 and width 130
 *    (清空 (607,168) 130x40, 发送 (607,232) 130x44)
 *  - input (12,232) 581x47, status (12,210); candidate bar
 *    (12,282) 776x36, hidden unless composing; keyboard (0,320)
 *    800x160 -- input bottom 279 and bar bottom 318 are both above
 *    the keyboard top, so the keyboard can never cover the input or
 *    the send button. (The input is 47px tall, not 44:
 *    lv_textarea_set_one_line resizes it to one line + padding;
 *    the bar sits 3px below it.)
 *  - history scroll (v2.10 fix): ta_hist is no longer DISABLED
 *    (v2.8 added it to stop the keyboard popping up, but
 *    lv_obj_hit_test returns false for DISABLED objects, so drags
 *    landed on scr_chat and never scrolled); CLICK_FOCUSABLE is
 *    cleared + cursor_click_pos(false), so a tap never focuses it
 *    or binds the keyboard.
 *
 * IME (pinyin, toneless, single syllable; GB2312 level 1+2, see
 * pinyin_data.c -- every candidate decodes from the 16px font):
 *  - typing is simulated the way the keyboard does it: append one
 *    char to the input text, set_text + cursor to end + VALUE_CHANGED
 *    (the keyboard's add_char fires the same event; the engine only
 *    ever reads the text back, so this drives the real code path).
 *  - type a syllable -> candidate bar with the right chars (level 1
 *    first); tap a candidate -> it replaces the run; space/punct
 *    commits the first candidate and keeps the char; digit 1-8
 *    selects that candidate on the current page (digit swallowed);
 *    backspace shrinks the run; a non-syllable run ("wifi") stays
 *    Latin with no bar; keyboard ✓ commits the first candidate.
 * Build: see test/run_asan.sh. Run from the tree root, under unshare
 * tmpfs /data (so no host /data/chat.conf can leak in).
 * Exit 0 = all checks pass. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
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
/* drag from (x0,y0) to (x1,y1) in small steps, as a finger would */
static void drag(int x0, int y0, int x1, int y1)
{
    int i;
    press(x0, y0);
    for (i = 1; i <= 10; i++) {
        stage_pt.x = x0 + (x1 - x0) * i / 10;
        stage_pt.y = y0 + (y1 - y0) * i / 10;
        pump(3);
    }
    release();
}
static void tap_obj(lv_obj_t *o)
{
    lv_area_t a; lv_obj_get_coords(o, &a);
    tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2);
}

/* --- chat-screen widgets, found by walking scr_chat's children --- */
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
static lv_obj_t *find_kb(void)
{
    for (uint32_t k = 0; k < lv_obj_get_child_cnt(scr_chat); k++) {
        lv_obj_t *c = lv_obj_get_child(scr_chat, k);
        if (lv_obj_check_type(c, &lv_keyboard_class)) return c;
    }
    return NULL;
}
/* the candidate bar: the 776x36 obj at (12,282) */
static lv_obj_t *find_ime_bar(void)
{
    for (uint32_t k = 0; k < lv_obj_get_child_cnt(scr_chat); k++) {
        lv_obj_t *c = lv_obj_get_child(scr_chat, k);
        lv_area_t a; lv_obj_get_coords(c, &a);
        if (a.x1 == 12 && a.y1 == 282 && lv_area_get_width(&a) == 776 &&
            lv_area_get_height(&a) == 36) return c;
    }
    return NULL;
}
static int bar_visible(void)
{
    lv_obj_t *b = find_ime_bar();
    return b && !lv_obj_has_flag(b, LV_OBJ_FLAG_HIDDEN);
}
static int kb_visible(void)
{
    lv_obj_t *kb = find_kb();
    return kb && !lv_obj_has_flag(kb, LV_OBJ_FLAG_HIDDEN);
}
/* candidate button i (0..7): the 76x32 buttons inside the bar */
static lv_obj_t *cand_btn(int i)
{
    lv_obj_t *bar = find_ime_bar();
    int seen = 0;
    if (!bar) return NULL;
    for (uint32_t k = 0; k < lv_obj_get_child_cnt(bar); k++) {
        lv_obj_t *c = lv_obj_get_child(bar, k);
        lv_area_t a; lv_obj_get_coords(c, &a);
        if (lv_area_get_width(&a) != 76 || lv_area_get_height(&a) != 32) continue;
        if (seen == i) return c;
        seen++;
    }
    return NULL;
}
static const char *cand_text(int i)
{
    lv_obj_t *b = cand_btn(i);
    if (!b) return "(no btn)";
    if (lv_obj_has_flag(b, LV_OBJ_FLAG_HIDDEN)) return "(hidden)";
    lv_obj_t *l = lv_obj_get_child(b, 0);
    return l ? lv_label_get_text(l) : "(no label)";
}
static lv_obj_t *page_btn(int dir)   /* dir -1 prev, +1 next */
{
    lv_obj_t *bar = find_ime_bar();
    if (!bar) return NULL;
    for (uint32_t k = 0; k < lv_obj_get_child_cnt(bar); k++) {
        lv_obj_t *c = lv_obj_get_child(bar, k);
        lv_area_t a; lv_obj_get_coords(c, &a);
        if (lv_area_get_width(&a) != 44 || lv_area_get_height(&a) != 32) continue;
        lv_obj_t *l = lv_obj_get_child(c, 0);
        if (!l) continue;
        if (dir < 0 && strcmp(lv_label_get_text(l), "<") == 0) return c;
        if (dir > 0 && strcmp(lv_label_get_text(l), ">") == 0) return c;
    }
    return NULL;
}
static int page_btn_visible(int dir)
{
    lv_obj_t *b = page_btn(dir);
    return b && !lv_obj_has_flag(b, LV_OBJ_FLAG_HIDDEN);
}

/* --- typing: append one char the way the keyboard does --- */
static lv_obj_t *ta_in;
static void type_char(char ch)
{
    const char *cur = lv_textarea_get_text(ta_in);
    char buf[1024];
    snprintf(buf, sizeof(buf), "%s%c", cur, ch);
    lv_textarea_set_text(ta_in, buf);
    lv_textarea_set_cursor_pos(ta_in, LV_TEXTAREA_CURSOR_LAST);
    lv_event_send(ta_in, LV_EVENT_VALUE_CHANGED, NULL);
    pump(3);
}
static void type_str(const char *s)
{
    while (*s) type_char(*s++);
}
static void set_input(const char *t)   /* replace whole text (backspace sim) */
{
    lv_textarea_set_text(ta_in, t);
    lv_textarea_set_cursor_pos(ta_in, LV_TEXTAREA_CURSOR_LAST);
    lv_event_send(ta_in, LV_EVENT_VALUE_CHANGED, NULL);
    pump(3);
}
static void clear_input(void) { set_input(""); }

int main(void)
{
    mkdir("/data", 0777);
    mkdir("/data/wallpaper", 0777);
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

    build_menu();
    build_net(); build_wp(); build_comms(); build_nes();
    build_dev(); build_clock(); build_time();
    ui_chat_build();
    toast_init();
    lv_scr_load(scr_chat);
    pump(10);

    ta_in = find_textarea_by_width(581);
    lv_obj_t *ta_h = find_textarea_by_width(508);
    lv_obj_t *back = find_btn_by_label("返回菜单");
    lv_obj_t *send = find_btn_by_label("发送");
    lv_obj_t *clear = find_btn_by_label("清空");
    lv_obj_t *kb = find_kb();
    lv_obj_t *bar = find_ime_bar();

    /* --- v2.10 layout --- */
    {
        lv_area_t a, b2;
        lv_obj_get_coords(ta_h, &a);
        CHECK(ta_h && a.x1 == 12 && a.y1 == 60 && a.x2 == 519 && a.y2 == 203,
              "history textarea at (12,60) 508x144 (v2.10: keyboard 160, history 144)");
        lv_obj_get_coords(back, &a);
        CHECK(back && a.x1 == 607 && a.y1 == 122 && a.x2 == 736 && a.y2 == 161,
              "返回菜单 at (607,122) 130x40 beside the history box");
        CHECK(back && lv_obj_get_parent(back) == scr_chat, "chat back button is a direct child of the screen");
        lv_obj_get_coords(ta_in, &a);
        CHECK(ta_in && a.x1 == 12 && a.y1 == 232 && a.x2 == 592 && a.y2 == 278,
              "input at (12,232) 581x47 (one_line resizes the 44px set_size)");
        lv_obj_get_coords(send, &a);
        CHECK(send && a.x1 == 607 && a.y1 == 232 && a.x2 == 736 && a.y2 == 275,
              "发送 at (607,232) 130x44");
        lv_obj_get_coords(clear, &a);
        CHECK(clear && a.x1 == 607 && a.y1 == 168 && a.x2 == 736 && a.y2 == 207,
              "清空 at (607,168) 130x40");
        /* all three buttons share the same left edge and width */
        lv_obj_get_coords(back, &a);
        lv_obj_get_coords(clear, &b2);
        CHECK(a.x1 == 607 && b2.x1 == 607, "返回菜单 and 清空 share left edge x=607");
        lv_obj_get_coords(send, &b2);
        CHECK(b2.x1 == 607, "发送 shares left edge x=607 with 返回菜单/清空");
        CHECK(lv_obj_get_width(back) == 130 && lv_obj_get_width(clear) == 130 &&
              lv_obj_get_width(send) == 130, "all three buttons are 130 wide");
        /* input right edge 592, 14px clear of 发送's left edge 607 */
        lv_obj_get_coords(ta_in, &a);
        CHECK(a.x2 == 592, "input right edge 592, 14px clear of 发送 (x=607)");
        lv_obj_get_coords(kb, &a);
        CHECK(kb && a.x1 == 0 && a.y1 == 320 && a.x2 == 799 && a.y2 == 479,
              "keyboard at (0,320) 800x160");
        {
            /* real button height, same formula LVGL uses in
             * lv_btnmatrix_set_map: content height minus the row
             * gaps, split over 4 rows (v2.9's 96px keyboard gave
             * ~15px keys; 160px gives ~31px -- the point of v2.10) */
            lv_coord_t ch = lv_obj_get_content_height(kb);
            lv_coord_t prow = lv_obj_get_style_pad_row(kb, LV_PART_MAIN);
            int row_h = (ch - prow * 3) / 4;
            char msg[160];
            snprintf(msg, sizeof(msg), "keyboard key height ~34px (content %d, row gap %d, /4 = %d; v2.9 was ~15px)",
                     (int)ch, (int)prow, row_h);
            CHECK(row_h >= 32 && row_h <= 38, msg);
        }
        CHECK(bar && lv_obj_has_flag(bar, LV_OBJ_FLAG_HIDDEN),
              "candidate bar hidden when idle");
        CHECK(ta_in && !kb_visible(), "keyboard hidden before input focus");
        /* input bottom 279 and bar bottom 318 both clear the keyboard top (320) */
        lv_area_t ia, ba;
        lv_obj_get_coords(ta_in, &ia);
        lv_obj_get_coords(bar, &ba);
        CHECK(ia.y2 == 278 && ba.y2 == 317,
              "input bottom 278 + bar bottom 317 both above keyboard top 320");
        /* candidate buttons sit inside the bar, left to right in
         * creation order (the first build had them shifted (+21,+21)
         * by the bar's inherited theme padding -- pad_all is 0 now) */
        {
            lv_obj_t *b0 = cand_btn(0), *b7 = cand_btn(7);
            lv_area_t c0, c7;
            lv_obj_get_coords(b0, &c0);
            lv_obj_get_coords(b7, &c7);
            CHECK(c0.x1 >= ba.x1 && c7.x2 <= ba.x2 && c0.y1 >= ba.y1 && c0.y2 <= ba.y2,
                  "candidate buttons are inside the bar (no padding shift)");
            CHECK(c0.x1 < c7.x1, "candidate buttons run left to right (cand 0 leftmost)");
        }
        /* back button (607..736) clears the history box (12..519) and the 48px toast strip */
        CHECK(back != NULL, "back button found");
    }

    /* --- v2.10 history scroll: DISABLED is gone, drags scroll --- */
    {
        /* fill the history with far more lines than the 144px box shows */
        char long_text[4096];
        int i;
        long_text[0] = '\0';
        for (i = 0; i < 30; i++) {
            char line[64];
            snprintf(line, sizeof(line), "> 历史行 %02d 内容内容内容\n", i);
            strncat(long_text, line, sizeof(long_text) - strlen(long_text) - 1);
        }
        lv_textarea_set_text(ta_h, long_text);
        pump(5);
        lv_obj_scroll_to_y(ta_h, 0, LV_ANIM_OFF);
        pump(5);
        CHECK(lv_obj_get_scroll_y(ta_h) == 0, "history scrolled to top before drag");
        drag(266, 180, 266, 80);   /* finger up: content scrolls down */
        pump(30);   /* let the scroll-throw animation settle */
        int y1 = lv_obj_get_scroll_y(ta_h);
        {
            char msg[128];
            snprintf(msg, sizeof(msg), "drag up on history scrolls content down (scroll_y 0 -> %d)", y1);
            CHECK(y1 > 0, msg);
        }
        drag(266, 80, 266, 180);   /* finger down: content scrolls back up */
        pump(30);   /* let the scroll-throw animation settle */
        {
            int y2 = lv_obj_get_scroll_y(ta_h);
            char msg[128];
            /* throw momentum overshoots the finger travel, so the
             * rest value need not be exactly 0 -- assert it came
             * most of the way back up instead */
            snprintf(msg, sizeof(msg), "drag down on history scrolls content back up (scroll_y %d -> %d)", y1, y2);
            CHECK(y2 < y1 - 50 && y2 < 30, msg);
        }
        /* tap on history: no focus, no keyboard (the v2.8 DISABLED
         * is gone, but CLICK_FOCUSABLE is cleared so it still never
         * takes focus or binds the keyboard) */
        tap(266, 130);
        CHECK(!lv_obj_has_state(ta_h, LV_STATE_FOCUSED), "tap on history does not focus it");
        CHECK(!kb_visible(), "tap on history does not pop the keyboard");
        CHECK(!lv_obj_has_state(ta_h, LV_STATE_DISABLED), "history is NOT disabled (v2.10 scroll fix)");
        CHECK(strstr(lv_textarea_get_text(ta_h), "历史行 00") != NULL,
              "history text intact after tap/drag");
        lv_textarea_set_text(ta_h, "输入问题，点发送。");
        pump(5);
    }

    /* --- IME: type "ni" -> candidates, first is 你, >8 so next shows --- */
    type_str("ni");
    CHECK(bar_visible(), "typing 'ni' shows the candidate bar");
    CHECK(strcmp(cand_text(0), "你") == 0, "first candidate for 'ni' is 你 (level 1 first)");
    CHECK(page_btn_visible(+1), "'ni' has >8 candidates, next-page button visible");
    CHECK(!page_btn_visible(-1), "prev-page button hidden on page 0");
    {
        /* candidate button labels use FONT_CJK (v2.8 lesson) */
        lv_obj_t *b0 = cand_btn(0);
        lv_obj_t *l0 = b0 ? lv_obj_get_child(b0, 0) : NULL;
        CHECK(l0 && lv_obj_get_style_text_font(l0, 0) == FONT_CJK,
              "candidate button label uses FONT_CJK");
    }

    /* --- tap candidate 0 -> 你, bar hides --- */
    tap_obj(cand_btn(0));
    CHECK(strcmp(lv_textarea_get_text(ta_in), "你") == 0, "tap candidate 0 inserts 你");
    CHECK(!bar_visible(), "candidate bar hides after selecting");
    clear_input();

    /* --- space commits the first candidate, space stays --- */
    type_str("ni ");
    CHECK(strcmp(lv_textarea_get_text(ta_in), "你 ") == 0, "typing 'ni ' commits 你 + keeps the space");
    CHECK(!bar_visible(), "bar hides after space commit");
    clear_input();

    /* --- punctuation commits the first candidate, punct stays --- */
    type_str("ni,");
    CHECK(strcmp(lv_textarea_get_text(ta_in), "你，") == 0, "typing 'ni,' commits 你 + keeps the comma");
    clear_input();

    /* --- multi-tone: zhong -> 中 first, 种/重 on page 0 --- */
    type_str("zhong");
    CHECK(strcmp(cand_text(0), "中") == 0, "first candidate for 'zhong' is 中");
    {
        int has_zhong = 0, has_chong = 0;
        for (int i = 0; i < 8; i++) {
            if (strcmp(cand_text(i), "种") == 0) has_zhong = 1;
            if (strcmp(cand_text(i), "重") == 0) has_chong = 1;
        }
        CHECK(has_zhong && has_chong, "page 0 for 'zhong' contains 种 and 重");
    }
    clear_input();

    /* --- ü as v: lv -> 绿 on page 0 (4th by raw char frequency --
     * 率/旅/律 are more frequent chars; 绿 is the one users mean in
     * chat, and it is one tap away), nv -> 女 first --- */
    type_str("lv");
    CHECK(strcmp(cand_text(0), "率") == 0, "first candidate for 'lv' is 率 (Jun Da frequency)");
    CHECK(strcmp(cand_text(3), "绿") == 0, "绿 is candidate 4 for 'lv' (same page, ü typed as v)");
    clear_input();
    type_str("nv");
    CHECK(strcmp(cand_text(0), "女") == 0, "first candidate for 'nv' is 女");
    clear_input();

    /* --- uppercase syllable works --- */
    type_str("NI");
    CHECK(bar_visible() && strcmp(cand_text(0), "你") == 0, "uppercase 'NI' also shows 你");
    clear_input();

    /* --- non-syllable stays Latin, no bar --- */
    type_str("wifi");
    CHECK(!bar_visible(), "typing 'wifi' (not a syllable) shows no candidate bar");
    CHECK(strcmp(lv_textarea_get_text(ta_in), "wifi") == 0, "'wifi' stays Latin");
    clear_input();

    /* --- digit 1-8 selects that candidate on the current page --- */
    type_str("ni");
    {
        char want[8];
        snprintf(want, sizeof(want), "%s", cand_text(1));   /* 2nd candidate */
        type_char('2');
        char msg[128];
        snprintf(msg, sizeof(msg), "typing '2' after 'ni' selects candidate 2 (%s), digit swallowed", want);
        CHECK(strcmp(lv_textarea_get_text(ta_in), want) == 0, msg);
        CHECK(!bar_visible(), "bar hides after digit select");
    }
    clear_input();

    /* --- digit 9 / 0 commit the first candidate and stay --- */
    type_str("ni9");
    CHECK(strcmp(lv_textarea_get_text(ta_in), "你9") == 0, "typing 'ni9' commits 你 + keeps 9");
    clear_input();

    /* --- pagination: 'yi' has 149 candidates --- */
    type_str("yi");
    {
        char page0[8];
        snprintf(page0, sizeof(page0), "%s", cand_text(0));
        tap_obj(page_btn(+1));
        char msg[128];
        snprintf(msg, sizeof(msg), "next page changes the first candidate (was %s, now %s)", page0, cand_text(0));
        CHECK(strcmp(cand_text(0), page0) != 0, msg);
        CHECK(page_btn_visible(-1), "prev-page button visible on page 1");
        tap_obj(page_btn(-1));
        CHECK(strcmp(cand_text(0), page0) == 0, "prev page returns to page 0");
    }
    clear_input();

    /* --- backspace shrinks the run: 'ni' -> 'n' keeps the bar
     * ("n" IS a syllable: interjection readings 哽/嗯/唔/哏), while
     * 'x' is not a syllable and hides it --- */
    type_str("ni");
    CHECK(bar_visible(), "bar up for 'ni' before backspace");
    set_input("n");
    CHECK(bar_visible(), "backspace to 'n' keeps the bar ('n' is a syllable: 哽/嗯/唔/哏)");
    CHECK(strcmp(cand_text(0), "哽") == 0, "first candidate for 'n' is 哽");
    set_input("x");
    CHECK(!bar_visible(), "backspace to 'x' (not a syllable) hides the bar");
    clear_input();

    /* --- two syllables in a row: 你 + 好 --- */
    type_str("ni");
    tap_obj(cand_btn(0));
    type_str("hao");
    CHECK(strcmp(cand_text(0), "好") == 0, "first candidate for 'hao' is 好");
    tap_obj(cand_btn(0));
    CHECK(strcmp(lv_textarea_get_text(ta_in), "你好") == 0, "two selections compose 你好");
    clear_input();

    /* --- candidate tap keeps the keyboard up (DEFOCUSED guard) --- */
    tap(302, 254);   /* focus the input -> keyboard shows (v2.10: input centre y 232+22) */
    CHECK(kb_visible(), "keyboard shows on input focus");
    type_str("ni");
    tap_obj(cand_btn(0));
    CHECK(strcmp(lv_textarea_get_text(ta_in), "你") == 0, "candidate tap inserts 你 (keyboard up)");
    CHECK(kb_visible(), "keyboard STAYS up after a candidate tap (not hidden by defocus)");
    clear_input();

    /* --- keyboard ✓ (READY): commits first candidate, then hides --- */
    type_str("ni");
    lv_event_send(kb, LV_EVENT_READY, NULL);
    pump(5);
    CHECK(strcmp(lv_textarea_get_text(ta_in), "你") == 0, "keyboard ✓ commits the first candidate");
    CHECK(kb_visible(), "keyboard stays up after ✓ commit (more typing possible)");
    lv_event_send(kb, LV_EVENT_READY, NULL);
    pump(5);
    CHECK(!kb_visible(), "keyboard ✓ with no composition hides the keyboard");
    clear_input();

    /* --- back returns to the menu --- */
    tap(672, 142);   /* centre of 返回菜单 at (607,122) */
    CHECK(lv_scr_act() == scr_menu, "back button returns to the menu");

    printf(failures ? "CHAT IME TEST: %d FAILURES\n" : "CHAT IME TEST: all checks passed\n", failures);
    return failures ? 1 : 0;
}
