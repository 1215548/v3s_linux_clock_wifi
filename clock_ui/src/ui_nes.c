/* ui_nes.c -- moved verbatim from main_clock.c (v1.1); no behaviour change.
 * v2.16.2: ROM_DIR is scanned RECURSIVELY (was: top level only) and the
 * extension is matched case-insensitively as a true suffix (was:
 * case-sensitive strstr(".nes"), which also matched "x.nes.bak").
 * Board report 2026-12-10: the user's Chinese ROMs live in a subfolder
 * (rom/hz/) and some end in uppercase .NES, so they never appeared in
 * the list even though the files are fine. A list button now shows the
 * path RELATIVE to ROM_DIR (e.g. "hz/[002] 桌面类 - 中国象棋.nes") and
 * nes_list_btn_cb() builds ROM_DIR + "/" + that relative path, so the
 * launched path includes the subdirectory. Recursion is bounded
 * (NES_SCAN_MAX_DEPTH) and never follows symlinks (lstat + S_ISLNK
 * skip), so a link out of the ROM tree or a link loop cannot be
 * scanned. FONT_CJK is still set on every list-button label (v2.16.1
 * fix -- do not regress it). */
#include "common.h"
#include "screenshot.h"
#include "nes.h"
#include <sys/stat.h>

/* v2.16.2: at most this many subdirectory levels below ROM_DIR. */
#define NES_SCAN_MAX_DEPTH 4
/* v2.16.2: longest relative path we show / launch. ROM_DIR (21 chars)
 * + "/" + rel must fit the 512-byte buffer in nes_list_btn_cb(). */
#define NES_REL_MAX 400


void nes_list_btn_cb(lv_event_t *e)
{
    lv_obj_t *btn = lv_event_get_target(e);
    lv_obj_t *l = lv_obj_get_child(btn, 0);
    const char *name = lv_label_get_text(l);
    /* v2.16.2: name is the path RELATIVE to ROM_DIR ("hz/foo.nes" for
     * a ROM in a subfolder, "foo.nes" for a top-level one), so the
     * launched path includes the subdirectory. */
    char rom[512]; snprintf(rom, sizeof(rom), "%s/%s", ROM_DIR, name);
    launch_nes(rom);
}

/* v2.16.2: true ".nes" suffix, case-insensitive. "x.nes.bak" must NOT
 * match (the old strstr(".nes") matched it); ".NES"/".Nes" must. */
static int nes_has_nes_ext(const char *name)
{
    size_t n = strlen(name);
    if (n < 4) return 0;
    const char *e = name + n - 4;
    return e[0] == '.' &&
           (e[1] == 'n' || e[1] == 'N') &&
           (e[2] == 'e' || e[2] == 'E') &&
           (e[3] == 's' || e[3] == 'S');
}

/* v2.16.2: scan one directory, recursing into subdirectories.
 * dir = absolute path being scanned, rel = its path relative to
 * ROM_DIR ("" for ROM_DIR itself), depth = 0 at ROM_DIR. */
static void nes_scan_dir(const char *dir, const char *rel, lv_obj_t *list,
                         int *n, int depth)
{
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.' &&
            (e->d_name[1] == '\0' ||
             (e->d_name[1] == '.' && e->d_name[2] == '\0')))
            continue;   /* skip "." and ".." */
        char full[512], subrel[512];
        if (snprintf(full, sizeof(full), "%s/%s", dir, e->d_name) >= (int)sizeof(full))
            continue;
        /* lstat, not stat: never follow a symlink, so a link out of
         * the ROM tree (or a link loop) is never scanned. */
        struct stat st;
        if (lstat(full, &st) != 0) continue;
        if (S_ISLNK(st.st_mode)) continue;
        if (snprintf(subrel, sizeof(subrel), "%s%s%s", rel,
                     rel[0] ? "/" : "", e->d_name) >= (int)sizeof(subrel))
            continue;
        if (strlen(subrel) > NES_REL_MAX) continue;
        if (S_ISDIR(st.st_mode)) {
            if (depth < NES_SCAN_MAX_DEPTH)
                nes_scan_dir(full, subrel, list, n, depth + 1);
        } else if (S_ISREG(st.st_mode) && nes_has_nes_ext(e->d_name)) {
            lv_obj_t *b = lv_list_add_btn(list, NULL, subrel);
            /* v2.16.1: the button's label (child 0, same child
             * nes_list_btn_cb() reads) needs FONT_CJK, otherwise
             * a Chinese ROM name renders blank -- LVGL's default
             * font is Montserrat 14 with no CJK glyphs (same
             * pitfall as the v2.8 chat screen: a new widget must
             * set its font explicitly). */
            lv_obj_t *l = lv_obj_get_child(b, 0);
            if (l) lv_obj_set_style_text_font(l, FONT_CJK, 0);
            lv_obj_add_event_cb(b, nes_list_btn_cb, LV_EVENT_CLICKED, NULL);
            (*n)++;
        }
    }
    closedir(d);
}

void build_nes(void)
{
    scr_nes = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr_nes, lv_color_hex(0x101418), 0);
    mk_topbar(scr_nes, "Nes游戏");
    mk_label(scr_nes, "游戏进行中：从屏幕上方向下滑动退出游戏", FONT_CJK, 0xaaaaaa, LV_ALIGN_TOP_LEFT, 20, 66);
    lv_obj_t *list = lv_list_create(scr_nes);
    /* v2.4: height 360 -> 320 (ends y=420) -- the old bottom reached
     * y=460 and covered the 返回菜单 button's new bottom-right spot
     * (434..474); the list scrolls, so nothing is lost. */
    lv_obj_set_size(list, 760, 320);  /* v1.9: bottom button removed, list back to full height */
    lv_obj_align(list, LV_ALIGN_TOP_LEFT, 20, 100);
    int n = 0;
    nes_scan_dir(ROM_DIR, "", list, &n, 0);
    if (!n) { lv_obj_t *t = lv_list_add_text(list, "未找到游戏：/usr/create_by_E/rom/ 下的 .nes 文件"); lv_obj_set_style_text_font(t, FONT_CJK, 0); }
}
