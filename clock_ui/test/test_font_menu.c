/* Host test for v2.6 item 2 (+ v2.7 话) -- the menu centre-disk font must contain
 * centre-disk font must contain every glyph of all 9 menu names, and
 * the added U+8BF4 (说) / U+8BDD (话) / U+5929 (天) / U+6C14 (气) /
 * U+00B0 (°) bitmaps must round-trip through the real LVGL decoder.
 *
 * Root cause: lv_font_gb2312_28.c (FONT_MID) had no cmap entry for 说,
 * so LVGL skipped it with zero advance and "系统说明" showed as
 * "系统明" in the centre disk. The fix appends the 说 glyph (id 431,
 * RLE-compressed bitmap rendered from Noto Sans CJK SC at 28px; see
 * test/gen_shuo_glyph.py) plus a one-codepoint cmap. v2.7 repeats the
 * same fix for 话 (id 432, test/gen_hua_glyph.py): without it "AI 对话"
 * would show as "AI 对".
 *
 * Checks:
 *  - for each of the 9 menu names, every character resolves in FONT_MID
 *    (lv_font_get_glyph_dsc succeeds, adv_w > 0)
 *  - 说 decodes to box 26x28, adv_w 28, and its pixels match
 *    test/shuo_golden.txt nibble for nibble (real decoder:
 *    lv_font_get_bitmap_fmt_txt, RLE + prefilter)
 *  - 话 decodes the same way against test/hua_golden.txt
 *  - 天 / 气 (v2.11, "天气" centre-disk name) decode the same way
 *    against test/tian_golden.txt / test/qi_golden.txt (° is checked
 *    in test_weather.c, where the temp label uses it)
 * Build: gcc -O1 -g -I. -Isrc test/test_font_menu.c <src/*.c except main>
 *        <lvgl sources> lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm
 * Run from the tree root (test/shuo_golden.txt is read relative to cwd).
 * Exit 0 = all checks pass. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "common.h"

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

static const char *menu_names[11] = {
    "网络设置", "壁纸设置", "系统说明", "Nes游戏", "设备详情", "时间设置", "AI 对话", "天气", "益智游戏", "音频设置", "返回首页",
};

/* v2.11: one golden check for a (cp, name, box_w, box_h, adv_w, ofs, file) */
static void check_golden(uint32_t cp, const char *name, int box_w, int box_h,
                         int adv_w, int ofs_x, int ofs_y, const char *golden)
{
    lv_font_glyph_dsc_t dsc;
    char msg[160];
    int has = lv_font_get_glyph_dsc(&lv_font_gb2312_28, &dsc, cp, 0);
    snprintf(msg, sizeof(msg), "U+%04X %s resolves in FONT_MID", cp, name);
    CHECK(has, msg);
    snprintf(msg, sizeof(msg), "%s adv_w == %d", name, adv_w);
    CHECK(has && dsc.adv_w == adv_w, msg);
    snprintf(msg, sizeof(msg), "%s box is %dx%d", name, box_w, box_h);
    CHECK(has && dsc.box_w == box_w && dsc.box_h == box_h, msg);
    snprintf(msg, sizeof(msg), "%s ofs is (%d,%d)", name, ofs_x, ofs_y);
    CHECK(has && dsc.ofs_x == ofs_x && dsc.ofs_y == ofs_y, msg);

    const uint8_t *bmp = lv_font_get_bitmap_fmt_txt(&lv_font_gb2312_28, cp);
    snprintf(msg, sizeof(msg), "%s bitmap decodes (non-NULL)", name);
    CHECK(bmp != NULL, msg);
    if (bmp) {
        FILE *f = fopen(golden, "r");
        snprintf(msg, sizeof(msg), "%s pixels match %s (real LVGL decoder)", name, golden);
        if (!f) {
            printf("  cannot open %s (run from tree root)\n", golden);
            CHECK(0, msg);
        } else {
            int match = 1, nonzero = 0;
            for (int y = 0; y < box_h && match; y++) {
                for (int x = 0; x < box_w; x++) {
                    int gold = 0;
                    if (fscanf(f, "%d", &gold) != 1) { match = 0; break; }
                    int idx = y * box_w + x;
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
            CHECK(match, msg);
        }
    }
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

    /* --- every menu-name glyph exists in FONT_MID (28px) --- */
    for (int i = 0; i < 11; i++) {
        int ok = 1, nchars = 0;
        const char *p = menu_names[i];
        while (*p) {
            uint32_t cp = utf8_next(&p);
            nchars++;
            lv_font_glyph_dsc_t dsc;
            if (!lv_font_get_glyph_dsc(&lv_font_gb2312_28, &dsc, cp, 0) || dsc.adv_w == 0) {
                printf("  missing glyph U+%04X in '%s'\n", cp, menu_names[i]);
                ok = 0;
            }
        }
        char msg[128];
        snprintf(msg, sizeof(msg), "FONT_MID has all %d glyphs of '%s'", nchars, menu_names[i]);
        CHECK(ok, msg);
    }

    /* --- 说: descriptor + real-decoder bitmap round-trip --- */
    lv_font_glyph_dsc_t dsc;
    int has = lv_font_get_glyph_dsc(&lv_font_gb2312_28, &dsc, 0x8BF4, 0);
    CHECK(has, "U+8BF4 说 resolves in FONT_MID");
    CHECK(has && dsc.adv_w == 28, "说 adv_w == 28");
    CHECK(has && dsc.box_w == 26 && dsc.box_h == 28, "说 box is 26x28");
    CHECK(has && dsc.ofs_x == 1 && dsc.ofs_y == -4, "说 ofs is (1,-4)");

    const uint8_t *bmp = lv_font_get_bitmap_fmt_txt(&lv_font_gb2312_28, 0x8BF4);
    CHECK(bmp != NULL, "说 bitmap decodes (non-NULL)");
    if (bmp) {
        FILE *f = fopen("test/shuo_golden.txt", "r");
        if (!f) {
            printf("  cannot open test/shuo_golden.txt (run from tree root)\n");
            CHECK(0, "说 pixels match test/shuo_golden.txt (real LVGL decoder)");
        } else {
            int match = 1, nonzero = 0;
            for (int y = 0; y < 28 && match; y++) {
                for (int x = 0; x < 26; x++) {
                    int gold = 0;
                    if (fscanf(f, "%d", &gold) != 1) { match = 0; break; }
                    int idx = y * 26 + x;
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
            CHECK(match, "说 pixels match test/shuo_golden.txt (real LVGL decoder)");
        }
    }

    /* --- 话 (v2.7): descriptor + real-decoder bitmap round-trip --- */
    has = lv_font_get_glyph_dsc(&lv_font_gb2312_28, &dsc, 0x8BDD, 0);
    CHECK(has, "U+8BDD 话 resolves in FONT_MID");
    CHECK(has && dsc.adv_w == 28, "话 adv_w == 28");
    CHECK(has && dsc.box_w == 26 && dsc.box_h == 28, "话 box is 26x28");
    CHECK(has && dsc.ofs_x == 1 && dsc.ofs_y == -4, "话 ofs is (1,-4)");

    bmp = lv_font_get_bitmap_fmt_txt(&lv_font_gb2312_28, 0x8BDD);
    CHECK(bmp != NULL, "话 bitmap decodes (non-NULL)");
    if (bmp) {
        FILE *f = fopen("test/hua_golden.txt", "r");
        if (!f) {
            printf("  cannot open test/hua_golden.txt (run from tree root)\n");
            CHECK(0, "话 pixels match test/hua_golden.txt (real LVGL decoder)");
        } else {
            int match = 1, nonzero = 0;
            for (int y = 0; y < 28 && match; y++) {
                for (int x = 0; x < 26; x++) {
                    int gold = 0;
                    if (fscanf(f, "%d", &gold) != 1) { match = 0; break; }
                    int idx = y * 26 + x;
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
            CHECK(match, "话 pixels match test/hua_golden.txt (real LVGL decoder)");
        }
    }

    /* --- 天 / 气 (v2.11): descriptor + real-decoder bitmap round-trip --- */
    check_golden(0x5929, "天", 26, 26, 28, 1, -4, "test/tian_golden.txt");
    check_golden(0x6C14, "气", 27, 28, 28, 0, -4, "test/qi_golden.txt");

    /* --- 音 / 频 (v2.17): the two audio-menu glyphs missing from the
     * 28px font (audit sparse miss); without them "音频设置" would show
     * as "  设置" in the menu centre disk. --- */
    check_golden(0x97F3, "音", 26, 28, 28, 1, -4, "test/audio_glyph_97F3_golden.txt");
    check_golden(0x9891, "频", 27, 28, 28, 1, -4, "test/audio_glyph_9891_golden.txt");

    printf(failures ? "FONT MENU TEST: %d FAILURES\n" : "FONT MENU TEST: all checks passed\n", failures);
    return failures ? 1 : 0;
}
