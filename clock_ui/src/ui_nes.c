/* ui_nes.c -- moved verbatim from main_clock.c (v1.1); no behaviour change. */
#include "common.h"
#include "screenshot.h"
#include "nes.h"


void nes_list_btn_cb(lv_event_t *e)
{
    lv_obj_t *btn = lv_event_get_target(e);
    lv_obj_t *l = lv_obj_get_child(btn, 0);
    const char *name = lv_label_get_text(l);
    char rom[512]; snprintf(rom, sizeof(rom), "%s/%s", ROM_DIR, name);
    launch_nes(rom);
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
    DIR *d = opendir(ROM_DIR);
    int n = 0;
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            if (strstr(e->d_name, ".nes")) {
                lv_obj_t *b = lv_list_add_btn(list, NULL, e->d_name);
                lv_obj_add_event_cb(b, nes_list_btn_cb, LV_EVENT_CLICKED, NULL);
                n++;
            }
        }
        closedir(d);
    }
    if (!n) { lv_obj_t *t = lv_list_add_text(list, "未找到游戏：/usr/create_by_E/rom/*.nes"); lv_obj_set_style_text_font(t, FONT_CJK, 0); }
}
