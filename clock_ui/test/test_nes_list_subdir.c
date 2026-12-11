/* Host test for v2.16.2 -- NES game list scans ROM_DIR recursively
 * and matches ".nes" case-insensitively as a true suffix.
 * Bug (board report 2026-12-10): build_nes() only scanned the top
 * level of ROM_DIR with case-sensitive strstr(".nes"), so Chinese
 * ROMs in a subfolder (rom/hz/) and files ending in uppercase .NES
 * never appeared in the list, even though the files are fine. The
 * fix recurses into subdirectories (bounded, never follows
 * symlinks), matches .nes/.NES/.Nes as a true suffix, and shows the
 * path relative to ROM_DIR as the button label, so the click
 * callback launches ROM_DIR + "/" + relative path.
 * Setup: a fake ROM dir /usr/create_by_E/rom with one top-level
 * .nes, one Chinese-named .NES (uppercase) in a subfolder, one
 * mixed-case .Nes two levels down, one "x.nes.bak" in the subfolder
 * AND one "top2.nes.bak" at the top level (both must NOT match --
 * the top-level one is what catches the old strstr(".nes") code)
 * and one non-.nes file in the subfolder. Checks:
 *  - exactly 3 list buttons appear
 *  - the top-level .nes is listed
 *  - the subfolder .NES is listed with the relative-path label
 *    "hz/[002] 桌面类 - 中国象棋.NES"
 *  - the nested .Nes is listed ("deep/deep.Nes")
 *  - "x.nes.bak" is NOT listed (suffix, not substring)
 *  - every button label's font is still FONT_CJK (v2.16.1 fix must
 *    not regress)
 *  - clicking the subfolder button launches the ROM path WITH the
 *    subdirectory (fake fceux records its argv, test_nes_launch
 *    pattern: NES_TEST_FCEUX_PATH / NES_TEST_NESPAD_PATH /
 *    NES_TEST_PAD_WAIT_MS=0)
 * Reverse validation: against the unpatched ui_nes.c this test must
 * FAIL on the button count, both subfolder checks, the .bak check
 * (old strstr(".nes") matches the top-level top2.nes.bak), the
 * FONT_CJK count (only 1 button exists, so nfont != 3) and the
 * click test (no subfolder button to click) -- 6 FAIL in total.
 * Build: gcc -O1 -g -I. -Isrc test/test_nes_list_subdir.c $(ls src/*.c | grep -v main.c)
 *        $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c
 *        lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm
 * Exit 0 = all checks pass. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include "common.h"
#include "nes.h"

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

static void write_file(const char *path, const char *content)
{
    FILE *f = fopen(path, "w");
    if (f) { fputs(content, f); fclose(f); }
}
static int file_has(const char *path, const char *needle)
{
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char buf[4096];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = 0;
    return strstr(buf, needle) != NULL;
}

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    /* --- fake ROM dir: top .nes, subfolder .NES (Chinese), nested
     * .Nes, plus a .nes.bak and a .txt that must both be skipped --- */
    mkdir("/data", 0777);
    mkdir("/data/wallpaper", 0777);
    mkdir("/usr/create_by_E", 0777);
    mkdir("/usr/create_by_E/rom", 0777);
    mkdir("/usr/create_by_E/rom/hz", 0777);
    mkdir("/usr/create_by_E/rom/deep", 0777);
    write_file("/usr/create_by_E/rom/top.nes", "x");
    write_file("/usr/create_by_E/rom/top2.nes.bak", "x");
    write_file("/usr/create_by_E/rom/hz/[002] 桌面类 - 中国象棋.NES", "x");
    write_file("/usr/create_by_E/rom/hz/x.nes.bak", "x");
    write_file("/usr/create_by_E/rom/hz/readme.txt", "x");
    write_file("/usr/create_by_E/rom/deep/deep.Nes", "x");

    /* --- fake fceux records its argv (the launched ROM path) --- */
    char fceux_sh[] = "/tmp/nes_subdir_fake_fceux";
    char fceux_mk[] = "/tmp/nes_subdir_fceux.marker";
    char fceux_src[1024];
    snprintf(fceux_src, sizeof(fceux_src),
        "#!/bin/sh\n"
        "echo \"args: $@\" >> \"%s\"\n"
        "exit 0\n", fceux_mk);
    write_file(fceux_sh, fceux_src);
    chmod(fceux_sh, 0755);
    unlink(fceux_mk);
    setenv("NES_TEST_FCEUX_PATH", fceux_sh, 1);
    setenv("NES_TEST_NESPAD_PATH", "/tmp/nes_subdir_no_such_nespad", 1);
    setenv("NES_TEST_PAD_WAIT_MS", "0", 1);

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

    int nbtn = 0, nfont = 0;
    int seen_top = 0, seen_hz = 0, seen_deep = 0, seen_bak = 0;
    lv_obj_t *hz_btn = NULL;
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
            if (!t) continue;
            if (strcmp(t, "top.nes") == 0) seen_top = 1;
            if (strcmp(t, "hz/[002] 桌面类 - 中国象棋.NES") == 0) { seen_hz = 1; hz_btn = b; }
            if (strcmp(t, "deep/deep.Nes") == 0) seen_deep = 1;
            if (strstr(t, "nes.bak") != NULL) seen_bak = 1;
        }
    }
    CHECK(nbtn == 3, "exactly 3 list buttons (both .bak files and .txt skipped)");
    CHECK(seen_top, "top-level .nes is still listed");
    CHECK(seen_hz, "subfolder .NES listed with relative-path label (hz/[002] ... .NES)");
    CHECK(seen_deep, "nested .Nes listed with relative-path label (deep/deep.Nes)");
    CHECK(!seen_bak, "no .nes.bak is listed (suffix match, not substring)");
    CHECK(nfont == 3, "every list button label still uses FONT_CJK (v2.16.1 no-regress)");

    /* --- clicking the subfolder button must launch the path WITH
     * the subdirectory --- */
    CHECK(hz_btn != NULL, "subfolder button found for the click test");
    if (hz_btn) {
        lv_event_send(hz_btn, LV_EVENT_CLICKED, NULL);
        CHECK(file_has(fceux_mk, "args: /usr/create_by_E/rom/hz/[002] 桌面类 - 中国象棋.NES"),
              "click on subfolder ROM launches /usr/create_by_E/rom/hz/...NES (subdir in path)");
    }

    /* --- cleanup fake ROM dir --- */
    unlink("/usr/create_by_E/rom/top.nes");
    unlink("/usr/create_by_E/rom/top2.nes.bak");
    unlink("/usr/create_by_E/rom/hz/[002] 桌面类 - 中国象棋.NES");
    unlink("/usr/create_by_E/rom/hz/x.nes.bak");
    unlink("/usr/create_by_E/rom/hz/readme.txt");
    unlink("/usr/create_by_E/rom/deep/deep.Nes");
    rmdir("/usr/create_by_E/rom/hz");
    rmdir("/usr/create_by_E/rom/deep");
    rmdir("/usr/create_by_E/rom");
    rmdir("/usr/create_by_E");
    unlink(fceux_sh);
    unlink(fceux_mk);

    if (failures) { printf("RESULT: %d FAIL\n", failures); return 1; }
    printf("RESULT: ALL PASS\n");
    return 0;
}
