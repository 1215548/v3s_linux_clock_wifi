/* ui_games.c -- v2.12: 益智游戏 screens (10th ring-menu item).
 *
 * Layout (800x480, fixed landscape -- chat/weather precedent; the
 * screens stay landscape when the home screen is portrait):
 *
 * scr_games (select): two big cards (五子棋 / 数独) + the standard
 *   bottom-right 返回菜单 from mk_topbar.
 * scr_gomoku: 15x15 board on the left (grid origin (24,56), 30 px
 *   cells, snap radius 15), right panel: status, mode, setup
 *   dropdowns (模式/难度/先后手) + 开始对局, 悔棋/重开/保存/载入.
 * scr_sudoku: 9x9 board on the left (origin (24,56), 44 px cells,
 *   thick lines on the 3x3 box borders), right panel: difficulty
 *   dropdown, status, 1-9 pad, 擦除/提示/新题目, 保存/载入.
 *
 * Event-callback rule (v2.7/v2.9): use lv_event_get_current_target(),
 * never lv_event_get_target() on bubbled events. Board children
 * (grid lines, stones, cell buttons' labels) are non-clickable so
 * taps reach the board container / the cell button itself.
 * Dropdowns carry EVENT_BUBBLE (v2.2) so a toast swipe starting on
 * them still reaches the screen handler. The gomoku board container
 * and the 81 sudoku cell buttons carry it too (v2.12 toast fix): a
 * swipe starting in the top 48px strip is re-targeted onto them
 * mid-gesture, and without the flag the PRESSING events never reach
 * the screen's toast handler.
 */
#include "common.h"
#include "games.h"
#include "ui_games.h"

/* --- 五子棋 geometry --- */
#define GM_GX0 24        /* grid origin, screen coords */
#define GM_GY0 56
#define GM_CELL 30
#define GM_SNAP 15

/* --- 数独 geometry --- */
#define SD_X0 24
#define SD_Y0 56
#define SD_CELL 44
/* v2.12.1: thin cell-line colour. Must contrast with the cell bg
 * 0x1a2733, the white player digits and the grey given digits (0x9fb0c0).
 * (Was 0x1a2733 == the bg, i.e. the "lines" were invisible by
 * construction -- see sd_build_board()/sd_repaint() below.) */
#define SD_CELL_LINE 0x4a5d75

/* v2.12.1: LVGL 8.3 lv_line_set_points() stores the POINTER to the
 * points array, it does NOT copy the points (lvgl/src/widgets/lv_line.c:
 * line->point_array = points; the DRAW_MAIN handler reads
 * line->point_array[i] at draw time). The v2.12 code passed a stack-local
 * pts[2] shared by every line; once the build function returned, the
 * stack was reused and all 30 gomoku lines + all 4 sudoku box lines drew
 * at garbage coordinates -- invisible on the board (and on the host).
 * Star points / stones / borders / labels store their geometry in the
 * object itself, which is why they rendered fine. Each line therefore
 * owns its own persistent 2-point array here. */
static lv_point_t gm_line_pts[GM_N * 2][2];   /* [2*i]=vertical, [2*i+1]=horizontal */
static lv_point_t sd_box_pts[4][2];           /* [2*i]=vertical, [2*i+1]=horizontal */

static gm_t g_gm;
static sd_t g_sd;
static int g_sd_ready = 0;   /* a puzzle has been generated */

/* --- 五子棋 widgets --- */
static lv_obj_t *g_gm_board = NULL;
static lv_obj_t *g_gm_stone[GM_N][GM_N];
static lv_obj_t *g_gm_lastmark = NULL;
static lv_obj_t *g_gm_status = NULL;
static lv_obj_t *g_gm_mode_lbl = NULL;
static lv_obj_t *g_gm_dd_mode = NULL;
static lv_obj_t *g_gm_dd_diff = NULL;
static lv_obj_t *g_gm_dd_first = NULL;
static lv_obj_t *g_gm_load_btn = NULL;

/* --- 数独 widgets --- */
static lv_obj_t *g_sd_cell_btn[81];
static lv_obj_t *g_sd_cell_lbl[81];
static lv_obj_t *g_sd_status = NULL;
static lv_obj_t *g_sd_dd_diff = NULL;
static lv_obj_t *g_sd_load_btn = NULL;
static int g_sd_sel = -1;    /* selected cell index, -1 = none */

static void games_dropdown_font(lv_obj_t *dd)
{
    lv_obj_set_style_text_font(dd, FONT_CJK, 0);
    lv_obj_t *list = lv_dropdown_get_list(dd);
    if (list) lv_obj_set_style_text_font(list, FONT_CJK, 0);
}

/* ================= select screen ================= */

static void games_card_cb(lv_event_t *e)
{
    int which = (int)(intptr_t)lv_event_get_user_data(e);
    if (which == 0) ui_gomoku_show();
    else ui_sudoku_show();
}

static lv_obj_t *games_mk_card(lv_obj_t *par, int x, int y, int w, int h,
                               const char *name, const char *desc,
                               int which)
{
    lv_obj_t *card = lv_btn_create(par);
    lv_obj_set_size(card, w, h);
    lv_obj_set_pos(card, x, y);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x1a2733), 0);
    lv_obj_set_style_border_color(card, lv_color_hex(0x1a2733), 0);
    lv_obj_set_style_border_width(card, 2, 0);
    lv_obj_set_style_radius(card, 12, 0);
    lv_obj_set_style_pad_all(card, 0, 0);
    lv_obj_add_event_cb(card, games_card_cb, LV_EVENT_CLICKED,
                        (void *)(intptr_t)which);
    lv_obj_t *n = lv_label_create(card);
    lv_label_set_text(n, name);
    lv_obj_set_style_text_font(n, FONT_MID, 0);
    lv_obj_set_style_text_color(n, lv_color_hex(0x00d4ff), 0);
    lv_obj_align(n, LV_ALIGN_CENTER, 0, -22);
    lv_obj_clear_flag(n, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *d = lv_label_create(card);
    lv_label_set_text(d, desc);
    lv_obj_set_style_text_font(d, FONT_CJK, 0);
    lv_obj_set_style_text_color(d, lv_color_hex(0xaaaaaa), 0);
    lv_obj_align(d, LV_ALIGN_CENTER, 0, 22);
    lv_obj_clear_flag(d, LV_OBJ_FLAG_CLICKABLE);
    return card;
}

/* ================= 五子棋 ================= */

static void gm_update_labels(void)
{
    char mb[96];
    if (!g_gm_status || !g_gm_mode_lbl) return;
    if (g_gm.over == GM_BLACK) lv_label_set_text(g_gm_status, "黑方胜！");
    else if (g_gm.over == GM_WHITE) lv_label_set_text(g_gm_status, "白方胜！");
    else if (g_gm.over == GM_OVER_DRAW) lv_label_set_text(g_gm_status, "和棋");
    else lv_label_set_text(g_gm_status,
                           g_gm.turn == GM_BLACK ? "轮到黑方" : "轮到白方");
    if (g_gm.mode == GM_MODE_TWO) {
        snprintf(mb, sizeof(mb), "双人对弈");
    } else {
        snprintf(mb, sizeof(mb), "单人 · %s · 你执%s",
                 g_gm.difficulty == GM_DIFF_EASY ? "简单" :
                 g_gm.difficulty == GM_DIFF_HARD ? "困难" : "中等",
                 g_gm.player == GM_BLACK ? "黑" : "白");
    }
    lv_label_set_text(g_gm_mode_lbl, mb);
}

static void gm_refresh_load_btn(void)
{
    if (!g_gm_load_btn) return;
    if (file_exists(GM_SAVE_PATH)) lv_obj_clear_state(g_gm_load_btn, LV_STATE_DISABLED);
    else lv_obj_add_state(g_gm_load_btn, LV_STATE_DISABLED);
}

/* (re)create the stone object at (r,c) for the colour on the board. */
static void gm_place_stone_ui(int r, int c)
{
    int col = g_gm.cell[r][c];
    lv_obj_t *st;
    if (col == GM_EMPTY) return;
    if (g_gm_stone[r][c]) lv_obj_del(g_gm_stone[r][c]);
    st = lv_obj_create(g_gm_board);
    lv_obj_set_size(st, 26, 26);
    lv_obj_set_pos(st, GM_GX0 + c * GM_CELL - 13 - 16, GM_GY0 + r * GM_CELL - 13 - 48);
    /* stone objects are children of the board container, whose
     * origin is (16,48): subtract it to get container-local coords. */
    lv_obj_set_style_radius(st, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(st, 1, 0);
    lv_obj_set_style_pad_all(st, 0, 0);
    if (col == GM_BLACK) {
        lv_obj_set_style_bg_color(st, lv_color_hex(0x000000), 0);
        lv_obj_set_style_border_color(st, lv_color_hex(0x555555), 0);
    } else {
        lv_obj_set_style_bg_color(st, lv_color_hex(0xf2f2f2), 0);
        lv_obj_set_style_border_color(st, lv_color_hex(0x888888), 0);
    }
    lv_obj_clear_flag(st, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(st, LV_OBJ_FLAG_SCROLLABLE);
    g_gm_stone[r][c] = st;
}

/* last-move marker: a small accent dot on top of the last stone.
 * Separate from stone creation: a full repaint must end with the
 * marker on g_gm.last_r/last_c, not on the last stone in scan order. */
static void gm_update_lastmark(void)
{
    if (g_gm_lastmark) { lv_obj_del(g_gm_lastmark); g_gm_lastmark = NULL; }
    if (g_gm.last_r < 0 || g_gm.last_c < 0) return;
    g_gm_lastmark = lv_obj_create(g_gm_board);
    lv_obj_set_size(g_gm_lastmark, 8, 8);
    lv_obj_set_pos(g_gm_lastmark, GM_GX0 + g_gm.last_c * GM_CELL - 4 - 16,
                   GM_GY0 + g_gm.last_r * GM_CELL - 4 - 48);
    lv_obj_set_style_radius(g_gm_lastmark, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(g_gm_lastmark, lv_color_hex(0x00d4ff), 0);
    lv_obj_set_style_border_width(g_gm_lastmark, 0, 0);
    lv_obj_set_style_pad_all(g_gm_lastmark, 0, 0);
    lv_obj_clear_flag(g_gm_lastmark, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(g_gm_lastmark, LV_OBJ_FLAG_SCROLLABLE);
}

static void gm_repaint(void)
{
    int r, c;
    for (r = 0; r < GM_N; r++)
        for (c = 0; c < GM_N; c++) {
            if (g_gm_stone[r][c]) { lv_obj_del(g_gm_stone[r][c]); g_gm_stone[r][c] = NULL; }
        }
    if (g_gm_lastmark) { lv_obj_del(g_gm_lastmark); g_gm_lastmark = NULL; }
    for (r = 0; r < GM_N; r++)
        for (c = 0; c < GM_N; c++)
            if (g_gm.cell[r][c] != GM_EMPTY) gm_place_stone_ui(r, c);
    gm_update_lastmark();
    gm_update_labels();
}

/* after the human's move in single mode, the computer replies at once. */
static void gm_maybe_ai_move(void)
{
    if (g_gm.mode != GM_MODE_SINGLE) return;
    if (g_gm.over) return;
    if (g_gm.turn == g_gm.player) return;
    if (gm_ai_move(&g_gm) == 0 && g_gm.last_r >= 0) {
        gm_place_stone_ui(g_gm.last_r, g_gm.last_c);
        gm_update_lastmark();
    }
    gm_update_labels();
}

static void gm_board_cb(lv_event_t *e)
{
    lv_indev_t *indev;
    lv_point_t pt;
    int r, c, dx, dy;
    (void)e;
    if (g_gm.over) return;
    if (g_gm.mode == GM_MODE_SINGLE && g_gm.turn != g_gm.player) return;
    indev = lv_indev_get_act();
    if (!indev) return;
    lv_indev_get_point(indev, &pt);
    /* nearest intersection; reject taps further than the snap radius. */
    c = (pt.x - GM_GX0 + GM_CELL / 2) / GM_CELL;
    r = (pt.y - GM_GY0 + GM_CELL / 2) / GM_CELL;
    if (r < 0 || r >= GM_N || c < 0 || c >= GM_N) return;
    dx = pt.x - (GM_GX0 + c * GM_CELL);
    dy = pt.y - (GM_GY0 + r * GM_CELL);
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;
    if (dx > GM_SNAP || dy > GM_SNAP) return;
    if (gm_place(&g_gm, r, c) != 0) return;
    gm_place_stone_ui(r, c);
    gm_update_lastmark();
    gm_update_labels();
    gm_maybe_ai_move();
}

static void gm_start_cb(lv_event_t *e)
{
    int mode, diff, first;
    (void)e;
    mode = (int)lv_dropdown_get_selected(g_gm_dd_mode);
    diff = (int)lv_dropdown_get_selected(g_gm_dd_diff);
    first = (int)lv_dropdown_get_selected(g_gm_dd_first);
    gm_new(&g_gm, mode, diff, first == 0 ? GM_BLACK : GM_WHITE);
    gm_repaint();
}

static void gm_undo_cb(lv_event_t *e)
{
    (void)e;
    if (gm_undo(&g_gm) > 0) gm_repaint();
}

static void gm_restart_cb(lv_event_t *e)
{
    (void)e;
    gm_new(&g_gm, g_gm.mode, g_gm.difficulty, g_gm.player);
    gm_repaint();
}

static void gm_save_cb(lv_event_t *e)
{
    (void)e;
    if (gm_save(&g_gm, GM_SAVE_PATH) == 0) gm_refresh_load_btn();
}

static void gm_load_cb(lv_event_t *e)
{
    gm_t tmp;
    (void)e;
    if (gm_load(&tmp, GM_SAVE_PATH) != 0) return;
    g_gm = tmp;
    lv_dropdown_set_selected(g_gm_dd_mode, (uint16_t)g_gm.mode);
    lv_dropdown_set_selected(g_gm_dd_diff, (uint16_t)g_gm.difficulty);
    lv_dropdown_set_selected(g_gm_dd_first, (uint16_t)(g_gm.player == GM_BLACK ? 0 : 1));
    gm_repaint();
}

static void gm_build_board(void)
{
    int i;
    /* Board container (16,48) 436x432: the clickable area + the
     * background. Grid lines and star points are its children (local
     * grid origin (8,8), 30 px cells), so stones -- also container
     * children, created later -- always draw above the lines. All of
     * them are non-clickable, so taps fall through to the container's
     * CLICKED handler (gm_board_cb).
     * v2.12.1: height was 428. LVGL positions children relative to the
     * content origin (parent coords + pad + border = (18,50) here, the
     * 2px border), so the 15th horizontal line lands at screen y=478
     * -- one row past a 428-tall container (bottom edge 475) and was
     * clipped away, leaving only 14 horizontal lines. 432 puts the
     * bottom edge at 479 and the bottom border (478-479) exactly on
     * the last line (same colour), so all 15 lines show. The tap
     * mapping (gm_board_cb, GM_GX0/GY0 + 15px snap) is unaffected. */
    g_gm_board = lv_obj_create(scr_gomoku);
    lv_obj_set_size(g_gm_board, 436, 432);   /* v2.12.1: was 428, see above */
    lv_obj_set_pos(g_gm_board, 16, 48);
    lv_obj_set_style_bg_color(g_gm_board, lv_color_hex(0x1f1a14), 0);
    lv_obj_set_style_border_color(g_gm_board, lv_color_hex(0x8a7a5a), 0);
    lv_obj_set_style_border_width(g_gm_board, 2, 0);
    lv_obj_set_style_radius(g_gm_board, 4, 0);
    lv_obj_set_style_pad_all(g_gm_board, 0, 0);
    lv_obj_clear_flag(g_gm_board, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(g_gm_board, gm_board_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_flag(g_gm_board, LV_OBJ_FLAG_EVENT_BUBBLE);
    /* v2.12 toast fix: the board spans (16,48)-(452,476), so a toast
     * swipe starting in the top 48px strip is re-targeted onto it
     * mid-gesture; without EVENT_BUBBLE the PRESSING events never
     * reach the screen's toast handler and the toast never opens
     * (caught by test_toast_screens in the v2.12 suite run). The
     * board's own CLICKED still fires first; bubbling only lets the
     * screen handler see PRESSED/PRESSING/RELEASED too. */
    /* v2.12.1: lines use the persistent gm_line_pts (see the note at the
     * top of this file) -- lv_line_set_points only stores the pointer. */
    for (i = 0; i < GM_N; i++) {
        lv_obj_t *ln = lv_line_create(g_gm_board);
        gm_line_pts[2 * i][0].x = 8 + i * GM_CELL; gm_line_pts[2 * i][0].y = 8;
        gm_line_pts[2 * i][1].x = 8 + i * GM_CELL; gm_line_pts[2 * i][1].y = 8 + 14 * GM_CELL;
        lv_line_set_points(ln, gm_line_pts[2 * i], 2);
        lv_obj_set_style_line_color(ln, lv_color_hex(0x8a7a5a), 0);
        lv_obj_set_style_line_width(ln, 1, 0);
        lv_obj_clear_flag(ln, LV_OBJ_FLAG_CLICKABLE);
        ln = lv_line_create(g_gm_board);
        gm_line_pts[2 * i + 1][0].x = 8; gm_line_pts[2 * i + 1][0].y = 8 + i * GM_CELL;
        gm_line_pts[2 * i + 1][1].x = 8 + 14 * GM_CELL; gm_line_pts[2 * i + 1][1].y = 8 + i * GM_CELL;
        lv_line_set_points(ln, gm_line_pts[2 * i + 1], 2);
        lv_obj_set_style_line_color(ln, lv_color_hex(0x8a7a5a), 0);
        lv_obj_set_style_line_width(ln, 1, 0);
        lv_obj_clear_flag(ln, LV_OBJ_FLAG_CLICKABLE);
    }
    /* star points (hoshi) */
    {
        static const int star[5][2] = {{3, 3}, {3, 11}, {11, 3}, {11, 11}, {7, 7}};
        for (i = 0; i < 5; i++) {
            lv_obj_t *dot = lv_obj_create(g_gm_board);
            lv_obj_set_size(dot, 6, 6);
            lv_obj_set_pos(dot, 8 + star[i][1] * GM_CELL - 3, 8 + star[i][0] * GM_CELL - 3);
            lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_bg_color(dot, lv_color_hex(0x8a7a5a), 0);
            lv_obj_set_style_border_width(dot, 0, 0);
            lv_obj_set_style_pad_all(dot, 0, 0);
            lv_obj_clear_flag(dot, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_clear_flag(dot, LV_OBJ_FLAG_SCROLLABLE);
        }
    }
    memset(g_gm_stone, 0, sizeof(g_gm_stone));
}

/* ================= 数独 ================= */

static void sd_update_status(void)
{
    char sb[64];
    int filled = 0, i;
    if (!g_sd_status) return;
    if (g_sd.over) { lv_label_set_text(g_sd_status, "完成！"); return; }
    for (i = 0; i < 81; i++)
        if (g_sd.puzzle[i] || g_sd.board[i]) filled++;
    snprintf(sb, sizeof(sb), "已填 %d/81", filled);
    lv_label_set_text(g_sd_status, sb);
}

static void sd_refresh_load_btn(void)
{
    if (!g_sd_load_btn) return;
    if (file_exists(SD_SAVE_PATH)) lv_obj_clear_state(g_sd_load_btn, LV_STATE_DISABLED);
    else lv_obj_add_state(g_sd_load_btn, LV_STATE_DISABLED);
}

static void sd_repaint(void)
{
    int i;
    for (i = 0; i < 81; i++) {
        char tb[4];
        int v = g_sd.puzzle[i] ? g_sd.puzzle[i] : g_sd.board[i];
        if (v) snprintf(tb, sizeof(tb), "%d", v);
        else tb[0] = '\0';
        lv_label_set_text(g_sd_cell_lbl[i], tb);
        /* given: dim text, not clickable. player: white, clickable.
         * conflict: red text. selected: accent border. */
        if (g_sd.puzzle[i]) {
            lv_obj_set_style_text_color(g_sd_cell_lbl[i], lv_color_hex(0x9fb0c0), 0);
            lv_obj_clear_flag(g_sd_cell_btn[i], LV_OBJ_FLAG_CLICKABLE);
        } else {
            lv_obj_set_style_text_color(g_sd_cell_lbl[i],
                sd_conflict(&g_sd, i) ? lv_color_hex(0xff6b6b) : lv_color_hex(0xffffff), 0);
            lv_obj_add_flag(g_sd_cell_btn[i], LV_OBJ_FLAG_CLICKABLE);
        }
        if (i == g_sd_sel) {
            lv_obj_set_style_border_color(g_sd_cell_btn[i], lv_color_hex(0x00d4ff), 0);
            lv_obj_set_style_border_width(g_sd_cell_btn[i], 2, 0);
        } else {
            /* v2.12.1: thin cell line, SD_CELL_LINE -- the old 0x1a2733
             * was identical to the cell bg, so the "lines" were
             * invisible. Selected cell keeps the 0x00d4ff/2px accent
             * above. */
            lv_obj_set_style_border_color(g_sd_cell_btn[i], lv_color_hex(SD_CELL_LINE), 0);
            lv_obj_set_style_border_width(g_sd_cell_btn[i], 1, 0);
        }
    }
    sd_update_status();
}

static void sd_new_puzzle(int difficulty)
{
    unsigned seed = (unsigned)time(NULL) ^ (unsigned)rand();
    if (sd_new(&g_sd, difficulty, seed) != 0) return;
    g_sd_ready = 1;
    g_sd_sel = -1;
    sd_repaint();
}

static void sd_cell_cb(lv_event_t *e)
{
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    g_sd_sel = idx;
    sd_repaint();
}

static void sd_digit_cb(lv_event_t *e)
{
    int v = (int)(intptr_t)lv_event_get_user_data(e);
    if (g_sd_sel < 0) return;
    if (sd_set(&g_sd, g_sd_sel, v) != 0) return;
    sd_repaint();
}

static void sd_erase_cb(lv_event_t *e)
{
    (void)e;
    if (g_sd_sel < 0) return;
    if (sd_set(&g_sd, g_sd_sel, 0) != 0) return;
    sd_repaint();
}

static void sd_hint_cb(lv_event_t *e)
{
    (void)e;
    if (sd_hint(&g_sd) >= 0) sd_repaint();
}

static void sd_new_btn_cb(lv_event_t *e)
{
    (void)e;
    sd_new_puzzle(g_sd.difficulty);
}

static void sd_diff_cb(lv_event_t *e)
{
    lv_obj_t *dd;
    int diff;
    if (lv_event_get_code(e) != LV_EVENT_VALUE_CHANGED) return;
    dd = lv_event_get_current_target(e);
    diff = (int)lv_dropdown_get_selected(dd);
    sd_new_puzzle(diff);
}

static void sd_save_cb(lv_event_t *e)
{
    (void)e;
    if (sd_save(&g_sd, SD_SAVE_PATH) == 0) sd_refresh_load_btn();
}

static void sd_load_cb(lv_event_t *e)
{
    sd_t tmp;
    (void)e;
    if (sd_load(&tmp, SD_SAVE_PATH) != 0) return;
    g_sd = tmp;
    g_sd_ready = 1;
    g_sd_sel = -1;
    lv_dropdown_set_selected(g_sd_dd_diff, (uint16_t)g_sd.difficulty);
    sd_repaint();
}

static void sd_build_board(void)
{
    int r, c, i;
    lv_obj_t *bg = lv_obj_create(scr_sudoku);
    lv_obj_set_size(bg, 396, 396);
    lv_obj_set_pos(bg, SD_X0, SD_Y0);
    lv_obj_set_style_bg_color(bg, lv_color_hex(0x141c26), 0);
    lv_obj_set_style_border_color(bg, lv_color_hex(0x8a97a8), 0);
    lv_obj_set_style_border_width(bg, 2, 0);
    lv_obj_set_style_radius(bg, 4, 0);
    lv_obj_set_style_pad_all(bg, 0, 0);
    lv_obj_clear_flag(bg, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(bg, LV_OBJ_FLAG_CLICKABLE);
    for (r = 0; r < 9; r++) {
        for (c = 0; c < 9; c++) {
            int idx = r * 9 + c;
            lv_obj_t *cell = lv_btn_create(scr_sudoku);
            lv_obj_set_size(cell, SD_CELL, SD_CELL);
            lv_obj_set_pos(cell, SD_X0 + c * SD_CELL, SD_Y0 + r * SD_CELL);
            lv_obj_set_style_bg_color(cell, lv_color_hex(0x1a2733), 0);
            /* v2.12.1: thin cell line -- the old border colour 0x1a2733
             * was identical to the cell bg, so no grid was visible. */
            lv_obj_set_style_border_color(cell, lv_color_hex(SD_CELL_LINE), 0);
            lv_obj_set_style_border_width(cell, 1, 0);
            lv_obj_set_style_radius(cell, 0, 0);
            lv_obj_set_style_pad_all(cell, 0, 0);
            lv_obj_clear_flag(cell, LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_add_event_cb(cell, sd_cell_cb, LV_EVENT_CLICKED,
                                (void *)(intptr_t)idx);
            lv_obj_add_flag(cell, LV_OBJ_FLAG_EVENT_BUBBLE);
            /* v2.12 toast fix: same as the gomoku board -- a toast
             * swipe starting in the top strip is re-targeted onto a
             * cell mid-gesture; without EVENT_BUBBLE the PRESSING
             * events never reach the screen's toast handler. */
            lv_obj_t *lb = lv_label_create(cell);
            lv_label_set_text(lb, "");
            lv_obj_set_style_text_font(lb, FONT_CJK, 0);
            lv_obj_set_style_text_color(lb, lv_color_hex(0xffffff), 0);
            lv_obj_center(lb);
            lv_obj_clear_flag(lb, LV_OBJ_FLAG_CLICKABLE);
            g_sd_cell_btn[idx] = cell;
            g_sd_cell_lbl[idx] = lb;
        }
    }
    /* thick 3x3 box borders (drawn above the cells).
     * v2.12.1: lines use the persistent sd_box_pts (see the note at the
     * top of this file) -- lv_line_set_points only stores the pointer;
     * the old stack-local pts[2] died with this block and the lines
     * drew at garbage coordinates. */
    {
        int xs[2] = {SD_X0 + 3 * SD_CELL, SD_X0 + 6 * SD_CELL};
        int ys[2] = {SD_Y0 + 3 * SD_CELL, SD_Y0 + 6 * SD_CELL};
        for (i = 0; i < 2; i++) {
            lv_obj_t *ln = lv_line_create(scr_sudoku);
            sd_box_pts[2 * i][0].x = xs[i]; sd_box_pts[2 * i][0].y = SD_Y0;
            sd_box_pts[2 * i][1].x = xs[i]; sd_box_pts[2 * i][1].y = SD_Y0 + 9 * SD_CELL;
            lv_line_set_points(ln, sd_box_pts[2 * i], 2);
            lv_obj_set_style_line_color(ln, lv_color_hex(0x8a97a8), 0);
            lv_obj_set_style_line_width(ln, 3, 0);
            lv_obj_clear_flag(ln, LV_OBJ_FLAG_CLICKABLE);
            ln = lv_line_create(scr_sudoku);
            sd_box_pts[2 * i + 1][0].x = SD_X0; sd_box_pts[2 * i + 1][0].y = ys[i];
            sd_box_pts[2 * i + 1][1].x = SD_X0 + 9 * SD_CELL; sd_box_pts[2 * i + 1][1].y = ys[i];
            lv_line_set_points(ln, sd_box_pts[2 * i + 1], 2);
            lv_obj_set_style_line_color(ln, lv_color_hex(0x8a97a8), 0);
            lv_obj_set_style_line_width(ln, 3, 0);
            lv_obj_clear_flag(ln, LV_OBJ_FLAG_CLICKABLE);
        }
    }
    (void)i;
}

/* ================= build / show ================= */

void ui_games_build(void)
{
    /* --- select screen --- */
    scr_games = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr_games, lv_color_hex(0x101418), 0);
    mk_topbar(scr_games, "益智游戏");
    games_mk_card(scr_games, 60, 140, 300, 160, "五子棋", "15×15 · 单人/双人", 0);
    games_mk_card(scr_games, 440, 140, 300, 160, "数独", "9×9 · 三档难度", 1);
    {
        lv_obj_t *hint = mk_label(scr_games, "点卡片进入", FONT_CJK, 0x888888,
                                  LV_ALIGN_TOP_MID, 0, 340);
        lv_obj_clear_flag(hint, LV_OBJ_FLAG_CLICKABLE);
    }

    /* --- gomoku screen --- */
    scr_gomoku = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr_gomoku, lv_color_hex(0x101418), 0);
    mk_topbar(scr_gomoku, "五子棋");
    gm_build_board();
    g_gm_status = mk_label(scr_gomoku, "轮到黑方", FONT_CJK, 0xffffff, LV_ALIGN_TOP_LEFT, 480, 64);
    lv_obj_set_width(g_gm_status, 300);
    g_gm_mode_lbl = mk_label(scr_gomoku, "", FONT_CJK, 0xaaaaaa, LV_ALIGN_TOP_LEFT, 480, 96);
    lv_obj_set_width(g_gm_mode_lbl, 300);
    mk_label(scr_gomoku, "模式", FONT_CJK, 0xaaaaaa, LV_ALIGN_TOP_LEFT, 480, 146);
    g_gm_dd_mode = lv_dropdown_create(scr_gomoku);
    lv_dropdown_set_options(g_gm_dd_mode, "单人\n双人");
    lv_dropdown_set_selected(g_gm_dd_mode, 0);
    lv_obj_set_size(g_gm_dd_mode, 120, 40);
    lv_obj_set_pos(g_gm_dd_mode, 530, 136);
    games_dropdown_font(g_gm_dd_mode);
    lv_obj_add_flag(g_gm_dd_mode, LV_OBJ_FLAG_EVENT_BUBBLE);
    mk_label(scr_gomoku, "难度", FONT_CJK, 0xaaaaaa, LV_ALIGN_TOP_LEFT, 660, 146);
    g_gm_dd_diff = lv_dropdown_create(scr_gomoku);
    lv_dropdown_set_options(g_gm_dd_diff, "简单\n中等\n困难");
    lv_dropdown_set_selected(g_gm_dd_diff, 1);
    lv_obj_set_size(g_gm_dd_diff, 90, 40);
    lv_obj_set_pos(g_gm_dd_diff, 700, 136);
    games_dropdown_font(g_gm_dd_diff);
    lv_obj_add_flag(g_gm_dd_diff, LV_OBJ_FLAG_EVENT_BUBBLE);
    mk_label(scr_gomoku, "先后手", FONT_CJK, 0xaaaaaa, LV_ALIGN_TOP_LEFT, 480, 196);
    g_gm_dd_first = lv_dropdown_create(scr_gomoku);
    lv_dropdown_set_options(g_gm_dd_first, "执黑先行\n执白后行");
    lv_dropdown_set_selected(g_gm_dd_first, 0);
    lv_obj_set_size(g_gm_dd_first, 120, 40);
    lv_obj_set_pos(g_gm_dd_first, 560, 186);
    games_dropdown_font(g_gm_dd_first);
    lv_obj_add_flag(g_gm_dd_first, LV_OBJ_FLAG_EVENT_BUBBLE);
    mk_btn(scr_gomoku, "开始对局", 700, 186, 90, 40, gm_start_cb, NULL);
    mk_btn(scr_gomoku, "悔棋", 480, 250, 130, 44, gm_undo_cb, NULL);
    mk_btn(scr_gomoku, "重开", 640, 250, 130, 44, gm_restart_cb, NULL);
    mk_btn(scr_gomoku, "保存进度", 480, 310, 130, 44, gm_save_cb, NULL);
    g_gm_load_btn = mk_btn(scr_gomoku, "载入进度", 640, 310, 130, 44, gm_load_cb, NULL);
    {
        lv_obj_t *hint = mk_label(scr_gomoku, "点棋盘落子 · 单人悔棋撤一轮", FONT_CJK,
                                  0x888888, LV_ALIGN_TOP_LEFT, 480, 372);
        lv_obj_set_width(hint, 300);
        lv_obj_clear_flag(hint, LV_OBJ_FLAG_CLICKABLE);
    }
    gm_new(&g_gm, GM_MODE_SINGLE, GM_DIFF_MEDIUM, GM_BLACK);
    gm_update_labels();
    gm_refresh_load_btn();

    /* --- sudoku screen (puzzle generated lazily on first show) --- */
    scr_sudoku = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr_sudoku, lv_color_hex(0x101418), 0);
    mk_topbar(scr_sudoku, "数独");
    sd_build_board();
    mk_label(scr_sudoku, "难度", FONT_CJK, 0xaaaaaa, LV_ALIGN_TOP_LEFT, 470, 66);
    g_sd_dd_diff = lv_dropdown_create(scr_sudoku);
    lv_dropdown_set_options(g_sd_dd_diff, "简单\n中等\n困难");
    lv_dropdown_set_selected(g_sd_dd_diff, 0);
    lv_obj_set_size(g_sd_dd_diff, 130, 40);
    lv_obj_set_pos(g_sd_dd_diff, 520, 56);
    games_dropdown_font(g_sd_dd_diff);
    lv_obj_add_flag(g_sd_dd_diff, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_add_event_cb(g_sd_dd_diff, sd_diff_cb, LV_EVENT_VALUE_CHANGED, NULL);
    g_sd_status = mk_label(scr_sudoku, "", FONT_CJK, 0xaaaaaa, LV_ALIGN_TOP_LEFT, 470, 110);
    lv_obj_set_width(g_sd_status, 300);
    {
        int d;
        for (d = 0; d < 9; d++) {
            char tb[4];
            int px = 470 + (d % 3) * 64, py = 150 + (d / 3) * 64;
            snprintf(tb, sizeof(tb), "%d", d + 1);
            mk_btn(scr_sudoku, tb, px, py, 56, 56, sd_digit_cb, (void *)(intptr_t)(d + 1));
        }
    }
    mk_btn(scr_sudoku, "擦除", 470, 350, 100, 40, sd_erase_cb, NULL);
    mk_btn(scr_sudoku, "提示", 580, 350, 100, 40, sd_hint_cb, NULL);
    mk_btn(scr_sudoku, "新题目", 690, 350, 100, 40, sd_new_btn_cb, NULL);
    mk_btn(scr_sudoku, "保存进度", 470, 400, 90, 40, sd_save_cb, NULL);
    g_sd_load_btn = mk_btn(scr_sudoku, "载入进度", 570, 400, 90, 40, sd_load_cb, NULL);
    sd_refresh_load_btn();
}

void ui_games_show(void)
{
    if (scr_games) show(scr_games);
}

const gm_t *ui_gomoku_state(void) { return &g_gm; }
const sd_t *ui_sudoku_state(void) { return &g_sd; }

void ui_gomoku_show(void)
{
    gm_refresh_load_btn();
    if (scr_gomoku) show(scr_gomoku);
}

void ui_sudoku_show(void)
{
    if (!g_sd_ready) sd_new_puzzle(SD_DIFF_EASY);
    sd_refresh_load_btn();
    if (scr_sudoku) show(scr_sudoku);
}
