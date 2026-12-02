/* ui_boot.c -- moved verbatim from main_clock.c (v1.1); no behaviour change. */
#include "common.h"


void build_boot(void)
{
    scr_boot = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr_boot, lv_color_hex(0x101418), 0);
    mk_label(scr_boot, "V3s 时钟", FONT_MID, 0x00d4ff, LV_ALIGN_TOP_MID, 0, 90);
    g_boot_bar = lv_bar_create(scr_boot);
    lv_obj_set_size(g_boot_bar, 480, 24);
    lv_obj_align(g_boot_bar, LV_ALIGN_CENTER, 0, -20);
    lv_bar_set_range(g_boot_bar, 0, 100);
    lv_bar_set_value(g_boot_bar, 0, LV_ANIM_OFF);
    g_boot_label = mk_label(scr_boot, "正在启动... 0%", FONT_CJK, 0xffffff, LV_ALIGN_CENTER, 0, 30);
    mk_label(scr_boot, "从屏幕右边缘向左滑动进入菜单", FONT_CJK, 0xaaaaaa, LV_ALIGN_BOTTOM_MID, 0, -40);
    mk_label(scr_boot, "点屏幕也可进入菜单", FONT_CJK, 0xaaaaaa, LV_ALIGN_BOTTOM_MID, 0, -16);
}
