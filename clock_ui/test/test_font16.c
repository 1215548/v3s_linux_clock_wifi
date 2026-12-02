/* Host test for v2.8 -- the 16px font (FONT_CJK) + the chat screen's fonts.
 *
 * Root cause of the board report (2026-12-02, AI 对话 screen: blank
 * 发送/清空 pills, invisible placeholder, status line showing only the
 * Latin fragments): ui_chat.c never set a font on ANY of its widgets, so
 * everything fell back to LV_FONT_DEFAULT (Montserrat 14, no CJK at all).
 * The 16px gb2312 font already contained all 43 chat chars -- the font
 * was never the problem for the chat screen. Fixed in ui_chat.c (every
 * chat widget now gets FONT_CJK); this test pins it.
 *
 * The audit (test/audit_font16.py) also found the 16px font genuinely
 * misses ONE char used by UI strings: U+00B7 (·), in the menu hint
 * '拖动旋转 · 点卡片或中间进入' and the toast hint '上滑或点空白处收起 ·
 * 下拉可改截图与时间位置'. Fixed the same way as the 28px 说/话 fixes
 * (test/gen_middot_glyph.py): appended glyph id 7541 + one-codepoint
 * cmap placed BEFORE the sparse cmap at range_start 164.
 *
 * Checks:
 *  (a) every char in the audited UI-string set (test/ui_chars_audit.h,
 *      359 chars) decodes from lv_font_gb2312_16 via the REAL LVGL
 *      decoder (lv_font_get_glyph_dsc succeeds, adv_w > 0).
 *  (b) the chat screen's own strings (both no-key status lines, 就绪,
 *      思考中…, 创建线程失败, 失败，点发送重试, 已清空, 输入问题，点发送。,
 *      输入问题…, 清空, 发送, "> " / "< " history prefixes -- v2.9
 *      replaced the old 你： / AI： prefixes) render with no skipped
 *      glyph: every char resolves AND lv_txt_get_width equals the sum
 *      of the per-char advances (a missing glyph contributes 0 width).
 *  (c) the added · glyph: descriptor (adv_w 16, box 4x4, ofs (6,4)) and
 *      its pixels match test/middot_golden.txt through the real decoder
 *      (lv_font_get_bitmap_fmt_txt, RLE + prefilter).
 *  (d) the chat screen's widgets actually USE FONT_CJK (history + input
 *      textareas, status label, 清空/发送 button labels) -- the
 *      regression test for the real root cause.
 * Build: gcc -O1 -g -I. -Isrc test/test_font16.c <src/*.c except main>
 *        <lvgl sources> lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm
 * Run from the tree root (test/middot_golden.txt is read relative to cwd).
 * Exit 0 = all checks pass. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "common.h"
#include "ui_chat.h"
#include "test/ui_chars_audit.h"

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

/* decode one UTF-8 char, return codepoint, advance *p */
static uint32_t utf8_next(const char **p)
{
    const unsigned char *s = (const unsigned char *)*p;
    uint32_t cp;
    if (s[0] < 0x80) { cp = s[0]; *p += 1; }
    else if ((s[0] & 0xE0) == 0xC0) { cp = ((s[0] & 0x1F) << 6) | (s[1] & 0x3F); *p += 2; }
    else if ((s[0] & 0xF0) == 0xE0) { cp = ((s[0] & 0x0F) << 12) | ((s[1] & 0x3F) << 6) | (s[2] & 0x3F); *p += 3; }
    else { cp = ((s[0] & 0x07) << 18) | ((s[1] & 0x3F) << 12) | ((s[2] & 0x3F) << 6) | (s[3] & 0x3F); *p += 4; }
    return cp;
}

/* every char of s resolves in font with adv_w > 0; returns #failures */
static int string_resolves(const lv_font_t *font, const char *s)
{
    int bad = 0;
    const char *p = s;
    while (*p) {
        uint32_t cp = utf8_next(&p);
        lv_font_glyph_dsc_t dsc;
        if (!lv_font_get_glyph_dsc(font, &dsc, cp, 0) || dsc.adv_w == 0) {
            printf("  missing glyph U+%04X in '%s'\n", cp, s);
            bad++;
        }
    }
    return bad;
}

/* sum of per-char advances along the real layout path (with kerning) */
static int string_adv_sum(const lv_font_t *font, const char *s)
{
    int sum = 0;
    const char *p = s;
    while (*p) {
        const char *save = p;
        uint32_t cp = utf8_next(&p);
        uint32_t next = 0;
        if (*p) { const char *q = p; next = utf8_next(&q); }
        (void)save;
        lv_font_glyph_dsc_t dsc;
        if (!lv_font_get_glyph_dsc(font, &dsc, cp, next)) return -1;
        sum += dsc.adv_w;
    }
    return sum;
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
static lv_obj_t *find_status(void)
{
    for (uint32_t k = 0; k < lv_obj_get_child_cnt(scr_chat); k++) {
        lv_obj_t *c = lv_obj_get_child(scr_chat, k);
        if (lv_obj_check_type(c, &lv_label_class)) return c;
    }
    return NULL;
}

static const char *chat_strings[] = {
    "未设 API Key：先在 /data/chat.conf 填 api_key",
    "未设置 API Key：请在 chat.conf 里填 api_key，或设环境变量 CHAT_API_KEY（Key 不要写进代码/仓库）",
    "就绪", "思考中…", "创建线程失败", "失败，点发送重试", "已清空",
    "输入问题，点发送。", "输入问题…", "清空", "发送", "> ", "< ", "你： ", "AI：", /* v2.9: "> "/"< " prefixes; 你：/AI： kept as font checks */
};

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

    /* --- (a) the whole audited UI-string char set decodes in 16px --- */
    {
        int bad = 0;
        const char *p = ui_audit_chars;
        int n = 0;
        while (*p) {
            uint32_t cp = utf8_next(&p);
            n++;
            lv_font_glyph_dsc_t dsc;
            if (!lv_font_get_glyph_dsc(&lv_font_gb2312_16, &dsc, cp, 0) || dsc.adv_w == 0) {
                printf("  missing glyph U+%04X in audited set\n", cp);
                bad++;
            }
        }
        char msg[128];
        snprintf(msg, sizeof(msg), "all %d audited UI chars decode in lv_font_gb2312_16 (got %d)", n, n);
        CHECK(n == UI_AUDIT_CHAR_COUNT && bad == 0, msg);
    }

    /* --- the 43 chat chars from the v2.8 brief, explicitly --- */
    {
        const char *chars43 = "不中仓代入写创发变在填境失就已库建思或未清点环码程空线绪置考要设试请败输进送里重量问题";
        int bad = string_resolves(&lv_font_gb2312_16, chars43);
        CHECK(bad == 0, "the 43 chat chars all resolve in lv_font_gb2312_16 (they were never missing)");
    }

    /* --- (b) chat strings: no skipped glyph, width == sum of advances --- */
    for (size_t i = 0; i < sizeof(chat_strings) / sizeof(chat_strings[0]); i++) {
        const char *s = chat_strings[i];
        int bad = string_resolves(&lv_font_gb2312_16, s);
        int sum = string_adv_sum(&lv_font_gb2312_16, s);
        lv_coord_t w = lv_txt_get_width(s, (uint32_t)strlen(s), &lv_font_gb2312_16, 0, LV_TEXT_FLAG_NONE);
        char msg[256];
        snprintf(msg, sizeof(msg), "'%s' renders fully in 16px (width %d == advances %d)", s, (int)w, sum);
        CHECK(bad == 0 && sum > 0 && w == sum, msg);
    }

    /* --- (c) the added · glyph: descriptor + real-decoder pixels --- */
    {
        lv_font_glyph_dsc_t dsc;
        int has = lv_font_get_glyph_dsc(&lv_font_gb2312_16, &dsc, 0xB7, 0);
        CHECK(has, "U+00B7 · resolves in FONT_CJK");
        CHECK(has && dsc.adv_w == 16, "· adv_w == 16 (256/16)");
        CHECK(has && dsc.box_w == 4 && dsc.box_h == 4, "· box is 4x4");
        CHECK(has && dsc.ofs_x == 6 && dsc.ofs_y == 4, "· ofs is (6,4) (mid-line band, same as …)");
        const uint8_t *bmp = lv_font_get_bitmap_fmt_txt(&lv_font_gb2312_16, 0xB7);
        CHECK(bmp != NULL, "· bitmap decodes (non-NULL)");
        if (bmp) {
            FILE *f = fopen("test/middot_golden.txt", "r");
            if (!f) {
                printf("  cannot open test/middot_golden.txt (run from tree root)\n");
                CHECK(0, "· pixels match test/middot_golden.txt (real LVGL decoder)");
            } else {
                int match = 1, nonzero = 0;
                for (int y = 0; y < 4 && match; y++) {
                    for (int x = 0; x < 4; x++) {
                        int gold = 0;
                        if (fscanf(f, "%d", &gold) != 1) { match = 0; break; }
                        int idx = y * 4 + x;
                        int got = (bmp[idx >> 1] >> ((idx & 1) ? 0 : 4)) & 0xF;
                        if (got != gold) {
                            printf("  pixel mismatch at (%d,%d): got %d want %d\n", x, y, got, gold);
                            match = 0; break;
                        }
                        if (got) nonzero++;
                    }
                }
                fclose(f);
                if (match && nonzero == 0) match = 0; /* blank bitmap is not a glyph */
                CHECK(match, "· pixels match test/middot_golden.txt (real LVGL decoder)");
            }
        }
    }

    /* --- (d) the chat screen's widgets actually use FONT_CJK ---
     * NOTE: the screen must be shown + pumped first: before the first
     * layout pass the input textarea reports its pre-layout size
     * (260px, not 581px) and the send button / keyboard report 0, so
     * the width-based lookup below would miss them. */
    build_menu();
    build_net(); build_wp(); build_comms(); build_nes();
    build_dev(); build_clock(); build_time();
    ui_chat_build();
    ui_chat_show();
    for (int i = 0; i < 10; i++) { lv_tick_inc(5); lv_timer_handler(); usleep(1000); }
    {
        lv_obj_t *ta_h = find_textarea_by_width(508);
        lv_obj_t *ta_in = find_textarea_by_width(581);
        lv_obj_t *st = find_status();
        lv_obj_t *b_clr = find_btn_by_label("清空");
        lv_obj_t *b_send = find_btn_by_label("发送");
        CHECK(ta_h && lv_obj_get_style_text_font(ta_h, LV_PART_MAIN) == &lv_font_gb2312_16,
              "history textarea uses FONT_CJK");
        CHECK(ta_in && lv_obj_get_style_text_font(ta_in, LV_PART_MAIN) == &lv_font_gb2312_16,
              "input textarea uses FONT_CJK (text + placeholder)");
        CHECK(st && lv_obj_get_style_text_font(st, LV_PART_MAIN) == &lv_font_gb2312_16,
              "status label uses FONT_CJK");
        lv_obj_t *l_clr = b_clr ? lv_obj_get_child(b_clr, 0) : NULL;
        lv_obj_t *l_send = b_send ? lv_obj_get_child(b_send, 0) : NULL;
        CHECK(l_clr && lv_obj_get_style_text_font(l_clr, LV_PART_MAIN) == &lv_font_gb2312_16,
              "清空 button label uses FONT_CJK");
        CHECK(l_send && lv_obj_get_style_text_font(l_send, LV_PART_MAIN) == &lv_font_gb2312_16,
              "发送 button label uses FONT_CJK");
    }

    printf(failures ? "FONT16 TEST: %d FAILURES\n" : "FONT16 TEST: all checks passed\n", failures);
    return failures ? 1 : 0;
}
