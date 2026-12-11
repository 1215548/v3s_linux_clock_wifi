/* Host test for v2.16.1 -- NES game-list buttons must use FONT_CJK.
 * Bug: build_nes() passed the ROM filename to lv_list_add_btn() but
 * never set a font on the button's label, so LVGL used its default
 * Montserrat 14 (no CJK glyphs) and a Chinese ROM name rendered blank
 * -- the same pitfall as the v2.8 chat screen (a new widget must set
 * its font explicitly; ui_chat.c documents it). The fix sets FONT_CJK
 * on child 0 of every list button (the label, the same child
 * nes_list_btn_cb() already reads).
 * Setup: a fake ROM dir /usr/create_by_E/rom with one ASCII .nes,
 * one Chinese-named .nes (UTF-8) and one non-.nes file. Checks:
 *  - exactly 2 list buttons appear (non-.nes skipped)
 *  - every button label's font is FONT_CJK
 *  - the label texts are exactly the two fixture names (order-free)
 * Reverse validation: against the unpatched ui_nes.c this test must
 * FAIL on the font checks (labels carry the default font).
 * Note: this only proves the font is set. Whether a real Chinese ROM
 * name renders correctly on the board also depends on the transfer
 * encoding -- LVGL decodes the filename as UTF-8; GBK bytes from
 * SecureCRT would show as wrong glyphs, not blank.
 * Build: gcc -O1 -g -I. -Isrc test/test_nes_list_font.c $(ls src/*.c | grep -v main.c)
 *        $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c
 *        lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm
 * Exit 0 = all checks pass. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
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
static void pump(int n)
{
    for (int i = 0; i < n; i++) { lv_tick_inc(5); lv_timer_handler(); usleep(1000); }
}

int main(void)
{
    /* --- fake ROM dir: 1 ASCII .nes, 1 Chinese .nes, 1 non-.nes --- */
    mkdir("/data", 0777);
    mkdir("/data/wallpaper", 0777);
    mkdir("/usr/create_by_E", 0777);
    mkdir("/usr/create_by_E/rom", 0777);
    FILE *f;
    f = fopen("/usr/create_by_E/rom/rabit.nes", "w"); if (f) fclose(f);
    f = fopen("/usr/create_by_E/rom/超级马里奥.nes", "w"); if (f) fclose(f);
    f = fopen("/usr/create_by_E/rom/readme.txt", "w"); if (f) fclose(f);

    lv_init();
    static lv_disp_draw_buf_t draw_buf;
    lv_disp_draw_buf_init(&draw_buf, buf1, NULL, 800 * 100);
    static lv_disp_drv_t disp_drv;
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = 800; disp_drv.ver_res = 480;
    disp_drv.flush_cb = dummy_flush; disp_drv.draw_buf = &draw_buf;
    lv_disp_drv_register(&disp_drv);

    ui_config_load();
    build_nes();
    pump(10);

    /* --- find the lv_list among scr_nes children --- */
    lv_obj_t *list = NULL;
    uint32_t nscr = lv_obj_get_child_cnt(scr_nes);
    for (uint32_t i = 0; i < nscr; i++) {
        lv_obj_t *c = lv_obj_get_child(scr_nes, i);
        if (lv_obj_check_type(c, &lv_list_class)) { list = c; break; }
    }
    CHECK(list != NULL, "NES screen contains an lv_list");

    int nbtn = 0, nfont = 0, seen_ascii = 0, seen_cjk = 0;
    if (list) {
        uint32_t n = lv_obj_get_child_cnt(list);
        for (uint32_t i = 0; i < n; i++) {
            lv_obj_t *b = lv_obj_get_child(list, i);
            if (lv_obj_get_child_cnt(b) == 0) continue; /* list text item, not a button */
            lv_obj_t *l = lv_obj_get_child(b, 0);
            if (!l) continue;
            nbtn++;
            if (lv_obj_get_style_text_font(l, 0) == FONT_CJK) nfont++;
            const char *t = lv_label_get_text(l);
            if (t && strcmp(t, "rabit.nes") == 0) seen_ascii = 1;
            if (t && strcmp(t, "超级马里奥.nes") == 0) seen_cjk = 1;
        }
    }
    CHECK(nbtn == 2, "exactly 2 list buttons (non-.nes file skipped)");
    CHECK(nfont == 2, "every list button label uses FONT_CJK");
    CHECK(seen_ascii, "ASCII ROM name appears as a button label");
    CHECK(seen_cjk, "Chinese ROM name appears as a button label (UTF-8 passthrough)");

    /* --- cleanup fake ROM dir --- */
    unlink("/usr/create_by_E/rom/rabit.nes");
    unlink("/usr/create_by_E/rom/超级马里奥.nes");
    unlink("/usr/create_by_E/rom/readme.txt");
    rmdir("/usr/create_by_E/rom");
    rmdir("/usr/create_by_E");

    if (failures) { printf("RESULT: %d FAIL\n", failures); return 1; }
    printf("RESULT: ALL PASS\n");
    return 0;
}
