/* ui_filelist.h -- v2.18: shared track-list component, used by the
 * recorder screen (scr_rec) and the MP3 player screen (scr_mp3)
 * with the SAME row layout: one row per file, "name   mm:ss", tap
 * the row to play; recordings additionally get a 删除 button per
 * row (music files do not -- delete stays recordings-only).
 *
 * Rows are built as plain containers inside a scrollable list
 * container (not lv_list: a list button cannot hold a second button
 * for delete). Callbacks are plain LVGL event callbacks: the row
 * index arrives as lv_event_get_user_data(e), and the caller's ud
 * (stashed on the list object) via tracklist_cb_ud(e). The item
 * array stays valid until the next refresh (refresh and clicks both
 * run on the LVGL thread, so no use-after-refresh).
 */
#ifndef UI_FILELIST_H
#define UI_FILELIST_H

#include "common.h"

/* One row. name is the bare file name; path is the full path
 * (kept for the callbacks); dur is the preformatted "mm:ss". */
typedef struct {
    char name[128];
    char path[512];
    char dur[16];
} track_item_t;

/* Create the scrollable list container at (x,y,w,h) on parent.
 * Rows are 48 px high with a 4 px gap. */
lv_obj_t *tracklist_create(lv_obj_t *parent, int x, int y, int w, int h);

/* Rebuild all rows from items[0..n). allow_delete shows a 删除
 * button on every row. empty_text is shown when n == 0 (e.g.
 * "暂无录音" / "暂无MP3文件"). play_cb may be NULL (rows not
 * clickable); del_cb may be NULL when allow_delete is 0. ud is
 * stashed on the list object and returned by tracklist_cb_ud(). */
void tracklist_refresh(lv_obj_t *list, const track_item_t *items, int n,
                       int allow_delete, const char *empty_text,
                       lv_event_cb_t play_cb, lv_event_cb_t del_cb, void *ud);

/* Row-callback helpers: the row index (lv_event_get_user_data) and
 * the ud stashed by tracklist_refresh(). */
int tracklist_cb_idx(lv_event_t *e);
void *tracklist_cb_ud(lv_event_t *e);

#endif /* UI_FILELIST_H */
