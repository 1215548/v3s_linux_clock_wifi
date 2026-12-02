/* ui_dev.c -- moved verbatim from main_clock.c (v1.1); no behaviour change. */
#include "common.h"
#include "screenshot.h"


void dev_refresh_cb(lv_event_t *e)
{
    (void)e;
    FILE *f = popen("ps 2>&1; echo '--- free ---'; free 2>&1; echo '--- df / ---'; df -h / 2>&1", "r");
    if (!f) { lv_textarea_set_text(g_dev_text, "ps/free/df 执行失败"); return; }
    char buf[6000]; size_t n = fread(buf, 1, sizeof(buf) - 1, f); buf[n] = 0; pclose(f);
    lv_textarea_set_text(g_dev_text, buf);
}
void build_dev(void)
{
    scr_dev = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr_dev, lv_color_hex(0x101418), 0);
    mk_topbar(scr_dev, "设备详情");
    /* v2.0.3 (user 2026-12-01 00:29): show the app version on this screen,
     * driven by APP_VERSION (common.h) -- every future build shows its
     * own version with no extra per-build step. */
    char vb[64];
    snprintf(vb, sizeof(vb), "程序版本：%s", APP_VERSION);
    mk_label(scr_dev, vb, FONT_CJK, 0x00d4ff, LV_ALIGN_TOP_LEFT, 20, 78);
    /* v2.2: EVENT_BUBBLE on the refresh button -- its top (y=66) is
     * inside the range a top-strip swipe crosses before dy >= 40. */
    lv_obj_t *ref = mk_btn(scr_dev, "刷新", 660, 66, 120, 44, dev_refresh_cb, NULL);
    lv_obj_add_flag(ref, LV_OBJ_FLAG_EVENT_BUBBLE);
    g_dev_text = lv_textarea_create(scr_dev);
    lv_obj_set_style_text_font(g_dev_text, FONT_CJK, 0);  /* v1.1: initial text is Chinese */
    /* v2.4: height 340 -> 300 (ends y=420) -- the old bottom reached
     * y=460 and covered the 返回菜单 button's new bottom-right spot
     * (434..474); the textarea scrolls, so nothing is lost. */
    lv_obj_set_size(g_dev_text, 760, 300);
    lv_obj_align(g_dev_text, LV_ALIGN_TOP_LEFT, 20, 120);
    lv_textarea_set_text(g_dev_text, "点“刷新”查看进程、内存、磁盘");
    lv_obj_add_flag(g_dev_text, LV_OBJ_FLAG_EVENT_BUBBLE);
    /* v2.2: EVENT_BUBBLE -- the textarea covers most of the screen,
     * so without it a tap on the output never reaches the screen's
     * toast handler (tap-outside-hide failed in the v2.1 probe).
     * Bubbling does not affect the textarea's own scrolling. */
    /* v1.5 (f): 底部备用按钮叠在文本区右下角（最后创建、最上层，点它回菜单；
     * 文本区内容会被挡住一小块，功能优先）。 */
}
