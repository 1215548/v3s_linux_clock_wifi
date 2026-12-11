/* ui_filelist.c -- v2.18: shared track-list component (see
 * ui_filelist.h). Rows are plain containers in a scrollable parent;
 * every label sets FONT_CJK explicitly (v2.8 lesson) and every
 * button carries EVENT_BUBBLE (v2.9 lesson: a control must not
 * swallow the toast swipe-dismiss). Long file names are cut with an
 * ellipsis (LV_LABEL_LONG_DOT) instead of overflowing the row. */
#include "ui_filelist.h"

#include <stdio.h>
#include <string.h>

#define TRACK_ROW_H 48
#define TRACK_ROW_GAP 4

lv_obj_t *tracklist_create(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *list = lv_obj_create(parent);
    lv_obj_set_size(list, w, h);
    lv_obj_align(list, LV_ALIGN_TOP_LEFT, x, y);
    lv_obj_set_style_bg_color(list, lv_color_hex(0x0c1015), 0);
    lv_obj_set_style_border_width(list, 0, 0);
    lv_obj_set_style_radius(list, 0, 0);
    lv_obj_set_style_pad_all(list, 0, 0);
    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_clear_flag(list, LV_OBJ_FLAG_SCROLL_ELASTIC);
    return list;
}

static lv_obj_t *track_row_btn(lv_obj_t *row, const char *txt, int x, int w,
                               lv_event_cb_t cb, int idx)
{
    lv_obj_t *b = lv_btn_create(row);
    lv_obj_set_size(b, w, TRACK_ROW_H);
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, x, 0);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)(intptr_t)idx);
    lv_obj_add_flag(b, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, FONT_CJK, 0);
    lv_obj_set_width(l, w - 16);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_align(l, LV_ALIGN_LEFT_MID, 8, 0);
    return b;
}

void tracklist_refresh(lv_obj_t *list, const track_item_t *items, int n,
                       int allow_delete, const char *empty_text,
                       lv_event_cb_t play_cb, lv_event_cb_t del_cb, void *ud)
{
    if (!list) return;
    lv_obj_clean(list);
    /* Stash the caller's ud on the list object (LVGL 8.3 has no
     * second user-data slot on the button: its user_data carries
     * the row index). Row callbacks read it back with
     * tracklist_cb_ud(). */
    lv_obj_set_user_data(list, ud);
    if (n <= 0 || !items) {
        lv_obj_t *t = lv_label_create(list);
        lv_label_set_text(t, empty_text ? empty_text : "暂无文件");
        lv_obj_set_style_text_font(t, FONT_CJK, 0);
        lv_obj_set_style_text_color(t, lv_color_hex(0x888888), 0);
        lv_obj_align(t, LV_ALIGN_TOP_LEFT, 12, 12);
        return;
    }
    /* v2.19 fix (first-entry empty list): a never-loaded screen's
     * objects still have zero coords -- lv_obj_set_size only writes
     * style + marks layout dirty, and layout normally runs when the
     * active screen refreshes. mp3_enter()/rec_enter() refresh
     * BEFORE show() (so no stale list flashes), so on first entry
     * lv_obj_get_width(list) read back 1 and every row was built
     * 1px wide (invisible); second entry worked because the screen
     * had been loaded once. Force layout first -- safe on a screen
     * that is not loaded yet. */
    lv_obj_update_layout(list);
    int list_w = lv_obj_get_width(list);
    for (int i = 0; i < n; i++) {
        lv_obj_t *row = lv_obj_create(list);
        lv_obj_set_size(row, list_w, TRACK_ROW_H);
        lv_obj_set_pos(row, 0, i * (TRACK_ROW_H + TRACK_ROW_GAP));
        lv_obj_set_style_bg_color(row, lv_color_hex(0x1a2733), 0);
        lv_obj_set_style_border_width(row, 0, 0);
        lv_obj_set_style_radius(row, 4, 0);
        lv_obj_set_style_pad_all(row, 0, 0);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLL_ELASTIC);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_CLICKABLE);
        char txt[160];
        snprintf(txt, sizeof(txt), "%s   %s", items[i].name, items[i].dur);
        int play_w = allow_delete ? (list_w - 120) : list_w;
        track_row_btn(row, txt, 0, play_w, play_cb, i);
        if (allow_delete && del_cb) {
            track_row_btn(row, "删除", list_w - 112, 104, del_cb, i);
        }
    }
}

int tracklist_cb_idx(lv_event_t *e)
{
    return (int)(intptr_t)lv_event_get_user_data(e);
}

void *tracklist_cb_ud(lv_event_t *e)
{
    lv_obj_t *btn = lv_event_get_target(e);
    if (!btn) return NULL;
    lv_obj_t *row = lv_obj_get_parent(btn);
    if (!row) return NULL;
    lv_obj_t *list = lv_obj_get_parent(row);
    if (!list) return NULL;
    return lv_obj_get_user_data(list);
}
