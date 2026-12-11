/* Host test for v2.12 -- 益智游戏: menu item, 五子棋 + 数独.
 * Real LVGL 8.3, no network, no mock server. One run, all checks:
 *
 *   menu: 10 cards, 36 deg spacing, AI 对话 still on top at
 *         startup; tapping 益智游戏 opens the select screen; both
 *         cards open their game screens; back buttons return.
 *         (v2.17: 11 cards, 360/11 deg spacing -- the count check
 *         below was updated; AI 对话 is still item 6 on top.)
 *   fonts: 益智游戏 / 五子棋 / 数独 resolve in FONT_MID; the five
 *         new glyphs (益智棋数独) match their golden files through
 *         the real LVGL decoder (same pattern as test_font_menu.c).
 *   gomoku rules (pure games.c): placement, occupied rejection,
 *         four-direction five wins, draw, undo (two-player 1 ply,
 *         single a full round), save/load round-trip.
 *   gomoku AI: all three difficulties take an immediate five and
 *         block the opponent's four; white-second opens with a
 *         computer stone; hard search returns a legal, sensible move
 *         with the board intact afterwards.
 *   gomoku UI: tap the board to place (human + AI reply), 悔棋,
 *         模式 dropdown + 开始对局 switches to two-player (no AI
 *         reply), 保存/载入 round-trip through the buttons.
 *   sudoku rules (pure games.c): generated puzzles have unique
 *         solutions with givens in the difficulty range; fill/erase,
 *         conflict highlighting, hint fills the solution value,
 *         solved detection, save/load round-trip, new puzzle differs.
 *   sudoku UI: tap a cell + a digit fills it, 擦除 clears it, 提示
 *         fills one cell from the solution, difficulty dropdown
 *         switch regenerates the puzzle.
 *
 * Build: see test/run_asan.sh (host libcurl). Run from the tree root,
 * under unshare tmpfs /data (so no host /data/games can leak in).
 * Exit 0 = all checks pass. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include "common.h"
#include "games.h"
#include "ui_games.h"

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

/* fake pointer indev: the test stages one point + pressed/released */
static lv_point_t stage_pt = {0, 0};
static lv_indev_state_t stage_state = LV_INDEV_STATE_REL;
static void fake_read(lv_indev_drv_t *drv, lv_indev_data_t *data)
{
    (void)drv;
    data->point = stage_pt;
    data->state = stage_state;
}
static void pump(int n)
{
    for (int i = 0; i < n; i++) { lv_tick_inc(5); lv_timer_handler(); usleep(1000); }
}
static void press(int x, int y) { stage_pt.x = x; stage_pt.y = y; stage_state = LV_INDEV_STATE_PR; pump(8); }
static void release(void) { stage_state = LV_INDEV_STATE_REL; pump(8); }
static void tap(int x, int y) { press(x, y); release(); pump(10); }

/* decode one UTF-8 char, return codepoint, advance *p */
static uint32_t utf8_next(const char **p)
{
    const unsigned char *s = (const unsigned char *)*p;
    uint32_t cp;
    if (s[0] < 0x80) { cp = s[0]; *p += 1; }
    else if ((s[0] & 0xE0) == 0xC0) { cp = ((s[0] & 0x1F) << 6) | (s[1] & 0x3F); *p += 2; }
    else { cp = ((s[0] & 0x0F) << 12) | ((s[1] & 0x3F) << 6) | (s[2] & 0x3F); *p += 3; }
    return cp;
}

static lv_obj_t *find_btn_on(lv_obj_t *scr, const char *text)
{
    for (uint32_t k = 0; k < lv_obj_get_child_cnt(scr); k++) {
        lv_obj_t *c = lv_obj_get_child(scr, k);
        if (!lv_obj_check_type(c, &lv_btn_class)) continue;
        lv_obj_t *lb = lv_obj_get_child(c, 0);
        if (lb && strcmp(lv_label_get_text(lb), text) == 0) return c;
    }
    return NULL;
}

static lv_obj_t *find_dd_at(lv_obj_t *scr, int x, int y)
{
    for (uint32_t k = 0; k < lv_obj_get_child_cnt(scr); k++) {
        lv_obj_t *c = lv_obj_get_child(scr, k);
        lv_area_t ar;
        if (!lv_obj_check_type(c, &lv_dropdown_class)) continue;
        lv_obj_get_coords(c, &ar);
        if (ar.x1 == x && ar.y1 == y) return c;
    }
    return NULL;
}

/* find a button by its top-left corner. Needed for the sudoku digit
 * pad: find_btn_on("5") would match a GIVEN cell displaying 5 first
 * (cells are created before the pad), so digits are found by position:
 * digit d sits at (470 + ((d-1)%3)*64, 150 + ((d-1)/3)*64), 56x56. */
static lv_obj_t *find_btn_at(lv_obj_t *scr, int x, int y)
{
    for (uint32_t k = 0; k < lv_obj_get_child_cnt(scr); k++) {
        lv_obj_t *c = lv_obj_get_child(scr, k);
        lv_area_t ar;
        if (!lv_obj_check_type(c, &lv_btn_class)) continue;
        lv_obj_get_coords(c, &ar);
        if (ar.x1 == x && ar.y1 == y) return c;
    }
    return NULL;
}

static const char *menu_names10[10] = {
    "网络设置", "壁纸设置", "系统说明", "Nes游戏", "设备详情", "时间设置", "AI 对话", "天气", "益智游戏", "返回首页",
};
static void card_centre(int i, int *x, int *y)
{
    for (uint32_t k = 0; k < lv_obj_get_child_cnt(scr_menu); k++) {
        lv_obj_t *c = lv_obj_get_child(scr_menu, k);
        lv_area_t ar; lv_obj_get_coords(c, &ar);
        if (lv_area_get_width(&ar) != 100 || lv_area_get_height(&ar) != 52) continue;
        lv_obj_t *lb = lv_obj_get_child(c, 0);
        if (lb && strcmp(lv_label_get_text(lb), menu_names10[i]) == 0) {
            *x = (ar.x1 + ar.x2) / 2; *y = (ar.y1 + ar.y2) / 2;
            return;
        }
    }
    *x = -1; *y = -1;
}

/* centre-disk name label text at startup (item 6, AI 对话, on top). */
static const char *menu_centre_name(void)
{
    for (uint32_t k = 0; k < lv_obj_get_child_cnt(scr_menu); k++) {
        lv_obj_t *c = lv_obj_get_child(scr_menu, k);
        lv_area_t ar; lv_obj_get_coords(c, &ar);
        if (lv_area_get_width(&ar) != 160 || lv_area_get_height(&ar) != 90) continue;
        lv_obj_t *lb = lv_obj_get_child(c, 0);
        if (lb) return lv_label_get_text(lb);
    }
    return "(no centre)";
}

/* --- golden check for one new 28px glyph (test_font_menu pattern) --- */
static void check_golden(uint32_t cp, const char *name, int box_w, int box_h,
                         int ofs_x, int ofs_y, const char *golden)
{
    lv_font_glyph_dsc_t dsc;
    char msg[160];
    int has = lv_font_get_glyph_dsc(&lv_font_gb2312_28, &dsc, cp, 0);
    snprintf(msg, sizeof(msg), "U+%04X %s resolves in FONT_MID", cp, name);
    CHECK(has, msg);
    snprintf(msg, sizeof(msg), "%s adv_w == 28", name);
    CHECK(has && dsc.adv_w == 28, msg);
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
            if (match && nonzero == 0) match = 0;
            CHECK(match, msg);
        }
    }
}

/* --- pure-logic helpers --- */
static void gm_setup(gm_t *g, int mode, int diff, int player, int turn)
{
    memset(g, 0, sizeof(*g));
    g->mode = mode; g->difficulty = diff; g->player = player;
    g->turn = turn; g->last_r = -1; g->last_c = -1;
}
static void gm_put(gm_t *g, int r, int c, int color)
{
    g->cell[r][c] = (int8_t)color;
    g->moves++;
}
static int sd_givens_count(const sd_t *s)
{
    int n = 0, i;
    for (i = 0; i < 81; i++) if (s->puzzle[i]) n++;
    return n;
}

int main(void)
{
    char msg[256];
    srand(1234);   /* deterministic easy-AI random picks */
    lv_init();
    static lv_disp_draw_buf_t draw_buf;
    lv_disp_draw_buf_init(&draw_buf, buf1, NULL, 800 * 100);
    static lv_disp_drv_t disp_drv;
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = 800; disp_drv.ver_res = 480;
    disp_drv.flush_cb = dummy_flush; disp_drv.draw_buf = &draw_buf;
    lv_disp_drv_register(&disp_drv);
    static lv_indev_drv_t indev_drv;
    lv_indev_drv_init(&indev_drv);
    indev_drv.type = LV_INDEV_TYPE_POINTER;
    indev_drv.read_cb = fake_read;
    lv_indev_drv_register(&indev_drv);

    /* same build order as main(): menu first, games screens before
     * toast_init so the toast can attach to them */
    build_menu();
    ui_games_build();
    toast_init();
    lv_scr_load(scr_menu);
    pump(10);

    /* ================= menu ================= */
    {
        int cards = 0;
        for (uint32_t k = 0; k < lv_obj_get_child_cnt(scr_menu); k++) {
            lv_obj_t *c = lv_obj_get_child(scr_menu, k);
            lv_area_t ar; lv_obj_get_coords(c, &ar);
            if (lv_area_get_width(&ar) == 100 && lv_area_get_height(&ar) == 52) cards++;
        }
        CHECK(cards == 11, "menu has 11 ring cards");
        CHECK(strcmp(menu_centre_name(), "AI 对话") == 0,
              "menu centre shows AI 对话 at startup (item 6 on top)");
        int cx, cy;
        card_centre(8, &cx, &cy);
        CHECK(cx >= 0, "益智游戏 card found on the ring (item 8)");
        if (cx >= 0) tap(cx, cy);
        CHECK(lv_scr_act() == scr_games, "tap on 益智游戏 card opens the select screen");
    }
    pump(10);
    CHECK(find_btn_on(scr_games, "五子棋") != NULL, "select screen has 五子棋 card");
    CHECK(find_btn_on(scr_games, "数独") != NULL, "select screen has 数独 card");
    {
        lv_obj_t *back = find_btn_on(scr_games, "返回菜单");
        int ok = 0;
        if (back) {
            lv_area_t ar; lv_obj_get_coords(back, &ar);
            ok = (ar.x1 == 662 && ar.y1 == 434);
        }
        CHECK(ok, "select screen back button is bottom-right (662,434)");
    }

    /* ================= fonts ================= */
    {
        const char *names[] = {"益智游戏", "五子棋", "数独"};
        int i;
        for (i = 0; i < 3; i++) {
            int ok = 1;
            const char *p = names[i];
            while (*p) {
                uint32_t cp = utf8_next(&p);
                lv_font_glyph_dsc_t dsc;
                if (!lv_font_get_glyph_dsc(&lv_font_gb2312_28, &dsc, cp, 0) || dsc.adv_w == 0) {
                    printf("  missing glyph U+%04X in '%s'\n", cp, names[i]);
                    ok = 0;
                }
            }
            snprintf(msg, sizeof(msg), "FONT_MID has all glyphs of '%s'", names[i]);
            CHECK(ok, msg);
        }
    }
    check_golden(0x76CA, "益", 26, 26, 1, -4, "test/games_glyph_76CA_golden.txt");
    check_golden(0x667A, "智", 25, 28, 1, -4, "test/games_glyph_667A_golden.txt");
    check_golden(0x68CB, "棋", 27, 28, 0, -4, "test/games_glyph_68CB_golden.txt");
    check_golden(0x6570, "数", 27, 28, 1, -4, "test/games_glyph_6570_golden.txt");
    check_golden(0x72EC, "独", 26, 28, 1, -4, "test/games_glyph_72EC_golden.txt");

    /* ================= gomoku rules (pure) ================= */
    {
        gm_t g;
        gm_new(&g, GM_MODE_TWO, GM_DIFF_MEDIUM, GM_BLACK);
        CHECK(gm_place(&g, 7, 7) == 0, "gomoku: place on empty point ok");
        CHECK(gm_place(&g, 7, 7) == -1, "gomoku: occupied point rejected");
        CHECK(gm_place(&g, -1, 0) == -1, "gomoku: out-of-range rejected");
        CHECK(g.moves == 1 && g.turn == GM_WHITE, "gomoku: turn flips after a move");
    }
    {
        /* four-direction wins, interleaved filler moves */
        gm_t g;
        int i;
        static const int fill[4][2] = {{0, 0}, {1, 0}, {2, 0}, {3, 0}};
        /* horizontal */
        gm_new(&g, GM_MODE_TWO, GM_DIFF_MEDIUM, GM_BLACK);
        for (i = 0; i < 4; i++) {
            gm_place(&g, 7, 3 + i);
            gm_place(&g, fill[i][0], fill[i][1]);
        }
        CHECK(g.over == 0, "gomoku: four in a row is not a win");
        gm_place(&g, 7, 7);
        CHECK(g.over == GM_BLACK, "gomoku: horizontal five wins");
        /* vertical */
        gm_new(&g, GM_MODE_TWO, GM_DIFF_MEDIUM, GM_BLACK);
        for (i = 0; i < 4; i++) {
            gm_place(&g, 3 + i, 7);
            gm_place(&g, fill[i][0], fill[i][1]);
        }
        gm_place(&g, 7, 7);
        CHECK(g.over == GM_BLACK, "gomoku: vertical five wins");
        /* diagonal */
        gm_new(&g, GM_MODE_TWO, GM_DIFF_MEDIUM, GM_BLACK);
        for (i = 0; i < 4; i++) {
            gm_place(&g, 3 + i, 3 + i);
            gm_place(&g, fill[i][0], fill[i][1]);
        }
        gm_place(&g, 7, 7);
        CHECK(g.over == GM_BLACK, "gomoku: diagonal five wins");
        /* anti-diagonal */
        gm_new(&g, GM_MODE_TWO, GM_DIFF_MEDIUM, GM_BLACK);
        for (i = 0; i < 4; i++) {
            gm_place(&g, 3 + i, 11 - i);
            gm_place(&g, fill[i][0], fill[i][1]);
        }
        gm_place(&g, 7, 7);
        CHECK(g.over == GM_BLACK, "gomoku: anti-diagonal five wins");
        /* no move after the game is over */
        CHECK(gm_place(&g, 0, 5) == -2, "gomoku: no placement after game over");
    }
    {
        /* draw: (r + 2c) % 4 pattern has max run 2 in every direction */
        gm_t g;
        int r, c;
        gm_new(&g, GM_MODE_TWO, GM_DIFF_MEDIUM, GM_BLACK);
        for (r = 0; r < GM_N; r++)
            for (c = 0; c < GM_N; c++)
                g.cell[r][c] = (int8_t)(((r + 2 * c) % 4 < 2) ? GM_BLACK : GM_WHITE);
        g.moves = GM_N * GM_N;
        CHECK(gm_evaluate(&g) == GM_OVER_DRAW, "gomoku: full board without five is a draw");
    }
    {
        /* undo: two-player pops 1 ply */
        gm_t g;
        gm_new(&g, GM_MODE_TWO, GM_DIFF_MEDIUM, GM_BLACK);
        gm_place(&g, 7, 7);
        gm_place(&g, 7, 8);
        CHECK(gm_undo(&g) == 1, "gomoku: two-player undo pops 1 ply");
        CHECK(g.moves == 1 && g.cell[7][8] == GM_EMPTY && g.turn == GM_WHITE,
              "gomoku: two-player undo restores turn and empties the point");
        CHECK(gm_undo(&g) == 1 && g.moves == 0, "gomoku: undo to empty board");
        CHECK(gm_undo(&g) == 0, "gomoku: undo on empty board is a no-op");
    }
    {
        /* undo: single pops a full round (AI + human) */
        gm_t g;
        gm_new(&g, GM_MODE_SINGLE, GM_DIFF_MEDIUM, GM_BLACK);
        gm_place(&g, 7, 7);
        gm_ai_move(&g);
        CHECK(g.moves == 2, "gomoku: single human + AI reply is 2 moves");
        CHECK(gm_undo(&g) == 2, "gomoku: single undo pops a full round");
        CHECK(g.moves == 0 && g.turn == GM_BLACK, "gomoku: single undo back to empty board");
    }

    /* ================= gomoku AI ================= */
    {
        int d;
        for (d = 0; d < 3; d++) {
            gm_t g;
            /* take an immediate five */
            gm_setup(&g, GM_MODE_SINGLE, d, GM_WHITE, GM_BLACK);
            gm_put(&g, 7, 3, GM_BLACK); gm_put(&g, 7, 4, GM_BLACK);
            gm_put(&g, 7, 5, GM_BLACK); gm_put(&g, 7, 6, GM_BLACK);
            gm_put(&g, 0, 0, GM_WHITE); gm_put(&g, 0, 1, GM_WHITE);
            gm_put(&g, 0, 2, GM_WHITE); gm_put(&g, 0, 3, GM_WHITE);
            gm_put(&g, 1, 0, GM_WHITE);
            CHECK(gm_ai_move(&g) == 0, "gomoku AI: move returned ok");
            snprintf(msg, sizeof(msg), "gomoku AI difficulty %d takes the immediate five", d);
            CHECK(g.over == GM_BLACK, msg);
            /* block the opponent's four: white 5,5..5,8, black stone
             * at 5,4 closes the left end, 5,9 is the only open end. */
            gm_setup(&g, GM_MODE_SINGLE, d, GM_WHITE, GM_BLACK);
            gm_put(&g, 5, 5, GM_WHITE); gm_put(&g, 5, 6, GM_WHITE);
            gm_put(&g, 5, 7, GM_WHITE); gm_put(&g, 5, 8, GM_WHITE);
            gm_put(&g, 5, 4, GM_BLACK); gm_put(&g, 0, 0, GM_BLACK);
            CHECK(gm_ai_move(&g) == 0, "gomoku AI: block move returned ok");
            snprintf(msg, sizeof(msg), "gomoku AI difficulty %d blocks the opponent's four at (5,9)", d);
            CHECK(g.cell[5][9] == GM_BLACK, msg);
            snprintf(msg, sizeof(msg), "gomoku AI difficulty %d does not lose after blocking", d);
            CHECK(g.over == GM_OVER_NONE, msg);
        }
    }
    {
        /* white-second: the computer (black) opens at the centre. */
        gm_t g;
        gm_new(&g, GM_MODE_SINGLE, GM_DIFF_HARD, GM_WHITE);
        CHECK(g.moves == 1 && g.cell[7][7] == GM_BLACK && g.turn == GM_WHITE,
              "gomoku: white-second opens with a computer stone at the centre");
    }
    {
        /* hard search: open three with both ends open -- the search
         * must extend it to an open four, and the board must be
         * intact afterwards (moves +1, turn back to the human). */
        gm_t g;
        gm_setup(&g, GM_MODE_SINGLE, GM_DIFF_HARD, GM_WHITE, GM_BLACK);
        gm_put(&g, 7, 5, GM_BLACK); gm_put(&g, 7, 6, GM_BLACK); gm_put(&g, 7, 7, GM_BLACK);
        gm_put(&g, 0, 0, GM_WHITE); gm_put(&g, 0, 1, GM_WHITE); gm_put(&g, 1, 0, GM_WHITE);
        CHECK(gm_ai_move(&g) == 0, "gomoku hard: search move returned ok");
        CHECK((g.cell[7][4] == GM_BLACK || g.cell[7][8] == GM_BLACK),
              "gomoku hard: extends the open three to an open four");
        CHECK(g.moves == 7 && g.turn == GM_WHITE && g.over == GM_OVER_NONE,
              "gomoku hard: board intact after search (moves +1, turn back)");
    }
    {
        /* save/load round-trip */
        gm_t g, h;
        int ok;
        gm_new(&g, GM_MODE_SINGLE, GM_DIFF_HARD, GM_WHITE);
        gm_place(&g, 7, 8);
        gm_ai_move(&g);
        gm_place(&g, 6, 6);
        CHECK(gm_save(&g, GM_SAVE_PATH) == 0, "gomoku: save writes the file");
        memset(&h, 0, sizeof(h));
        CHECK(gm_load(&h, GM_SAVE_PATH) == 0, "gomoku: load reads the file");
        ok = (memcmp(h.cell, g.cell, sizeof(g.cell)) == 0 &&
              h.moves == g.moves && h.turn == g.turn && h.mode == g.mode &&
              h.difficulty == g.difficulty && h.player == g.player &&
              h.over == g.over && h.last_r == g.last_r && h.last_c == g.last_c);
        CHECK(ok, "gomoku: save/load round-trip restores board + turn + settings");
        CHECK(gm_load(&h, "/data/games/no_such_file.json") != 0,
              "gomoku: load of a missing file fails cleanly");
    }

    /* ================= gomoku UI ================= */
    {
        lv_obj_t *card = find_btn_on(scr_games, "五子棋");
        CHECK(card != NULL, "gomoku UI: 五子棋 card found");
        if (card) {
            lv_area_t ar; lv_obj_get_coords(card, &ar);
            tap((ar.x1 + ar.x2) / 2, (ar.y1 + ar.y2) / 2);
        }
        CHECK(lv_scr_act() == scr_gomoku, "gomoku UI: tap on 五子棋 card opens the gomoku screen");
    }
    pump(10);
    {
        const gm_t *st = ui_gomoku_state();
        CHECK(st->mode == GM_MODE_SINGLE && st->difficulty == GM_DIFF_MEDIUM &&
              st->player == GM_BLACK && st->moves == 0,
              "gomoku UI: default game is single/medium/black, empty board");
        /* tap the (7,7) intersection: human places, AI replies. */
        tap(24 + 7 * 30, 56 + 7 * 30);
        st = ui_gomoku_state();
        CHECK(st->moves == 2 && st->cell[7][7] == GM_BLACK && st->turn == GM_BLACK,
              "gomoku UI: tap places a stone and the AI replies (2 moves, black to move)");
        /* tap an occupied point: rejected, no new stone. */
        tap(24 + 7 * 30, 56 + 7 * 30);
        CHECK(ui_gomoku_state()->moves == 2, "gomoku UI: tap on an occupied point is rejected");
        /* 悔棋: back to an empty board. */
        lv_obj_t *undo = find_btn_on(scr_gomoku, "悔棋");
        CHECK(undo != NULL, "gomoku UI: 悔棋 button found");
        if (undo) {
            lv_area_t ar; lv_obj_get_coords(undo, &ar);
            tap((ar.x1 + ar.x2) / 2, (ar.y1 + ar.y2) / 2);
        }
        CHECK(ui_gomoku_state()->moves == 0, "gomoku UI: 悔棋 undoes the round");
        /* switch to two-player via the 模式 dropdown + 开始对局. */
        lv_obj_t *dd = find_dd_at(scr_gomoku, 530, 136);
        CHECK(dd != NULL, "gomoku UI: 模式 dropdown found");
        if (dd) lv_dropdown_set_selected(dd, 1);
        lv_obj_t *start = find_btn_on(scr_gomoku, "开始对局");
        CHECK(start != NULL, "gomoku UI: 开始对局 button found");
        if (start) {
            lv_area_t ar; lv_obj_get_coords(start, &ar);
            tap((ar.x1 + ar.x2) / 2, (ar.y1 + ar.y2) / 2);
        }
        CHECK(ui_gomoku_state()->mode == GM_MODE_TWO && ui_gomoku_state()->moves == 0,
              "gomoku UI: 开始对局 starts a two-player game");
        tap(24 + 7 * 30, 56 + 7 * 30);
        CHECK(ui_gomoku_state()->moves == 1 && ui_gomoku_state()->turn == GM_WHITE,
              "gomoku UI: two-player tap places one stone, no AI reply");
        /* 保存/载入 through the buttons. */
        lv_obj_t *save = find_btn_on(scr_gomoku, "保存进度");
        lv_obj_t *load = find_btn_on(scr_gomoku, "载入进度");
        CHECK(save != NULL && load != NULL, "gomoku UI: save/load buttons found");
        if (save) {
            lv_area_t ar; lv_obj_get_coords(save, &ar);
            tap((ar.x1 + ar.x2) / 2, (ar.y1 + ar.y2) / 2);
        }
        CHECK(file_exists(GM_SAVE_PATH), "gomoku UI: 保存进度 writes the save file");
        tap(24 + 8 * 30, 56 + 7 * 30);   /* one more stone: 2 moves */
        CHECK(ui_gomoku_state()->moves == 2, "gomoku UI: second stone placed");
        if (load) {
            lv_area_t ar; lv_obj_get_coords(load, &ar);
            tap((ar.x1 + ar.x2) / 2, (ar.y1 + ar.y2) / 2);
        }
        CHECK(ui_gomoku_state()->moves == 1, "gomoku UI: 载入进度 restores the saved position");
        {
            lv_obj_t *back = find_btn_on(scr_gomoku, "返回菜单");
            int ok = 0;
            if (back) {
                lv_area_t ar; lv_obj_get_coords(back, &ar);
                ok = (ar.x1 == 662 && ar.y1 == 434);
                tap((ar.x1 + ar.x2) / 2, (ar.y1 + ar.y2) / 2);
            }
            CHECK(ok, "gomoku UI: back button is bottom-right (662,434)");
        }
        CHECK(lv_scr_act() == scr_menu, "gomoku UI: 返回菜单 goes back to the menu");
    }
    pump(10);

    /* ================= sudoku rules (pure) ================= */
    {
        int d;
        for (d = 0; d < 3; d++) {
            sd_t s;
            int givens, lo, hi;
            CHECK(sd_new(&s, d, 1000 + d) == 0, "sudoku: generation ok");
            givens = sd_givens_count(&s);
            lo = sd_givens[d] - 4; hi = sd_givens[d] + 4;
            snprintf(msg, sizeof(msg), "sudoku: difficulty %d givens %d in [%d,%d]",
                     d, givens, lo, hi);
            CHECK(givens >= lo && givens <= hi, msg);
            snprintf(msg, sizeof(msg), "sudoku: difficulty %d puzzle has a unique solution", d);
            CHECK(sd_count_solutions(s.puzzle, 2) == 1, msg);
        }
    }
    {
        sd_t s, t;
        int i, empty = -1;
        CHECK(sd_new(&s, SD_DIFF_EASY, 4242) == 0, "sudoku: easy puzzle generated");
        for (i = 0; i < 81; i++) if (!s.puzzle[i]) { empty = i; break; }
        CHECK(empty >= 0, "sudoku: puzzle has empty cells");
        /* given cells are locked */
        {
            int given = -1;
            for (i = 0; i < 81; i++) if (s.puzzle[i]) { given = i; break; }
            CHECK(sd_set(&s, given, 5) == -1, "sudoku: given cell is locked");
        }
        /* fill + erase */
        CHECK(sd_set(&s, empty, 5) == 0, "sudoku: fill an empty cell");
        CHECK(s.board[empty] == 5, "sudoku: filled value sticks");
        CHECK(sd_set(&s, empty, 0) == 0 && s.board[empty] == 0, "sudoku: erase clears the cell");
        /* conflict: duplicate a given's value in its row */
        {
            int given = -1, row, target = -1, v;
            for (i = 0; i < 81; i++) if (s.puzzle[i]) { given = i; break; }
            row = given / 9; v = s.puzzle[given];
            for (i = 0; i < 9; i++) {
                int j = row * 9 + i;
                if (j != given && !s.puzzle[j]) { target = j; break; }
            }
            CHECK(target >= 0, "sudoku: found an empty cell in the given's row");
            sd_set(&s, target, v);
            CHECK(sd_conflict(&s, target) == 1, "sudoku: duplicate in a row is a conflict");
            sd_set(&s, target, 0);
            CHECK(sd_conflict(&s, target) == 0, "sudoku: conflict clears after erase");
        }
        /* hint fills the solution value */
        {
            int h = sd_hint(&s);
            CHECK(h >= 0 && s.board[h] == s.sol[h], "sudoku: hint fills the solution value");
        }
        /* solved: fill everything from the solution */
        for (i = 0; i < 81; i++)
            if (!s.puzzle[i] && !s.board[i]) sd_set(&s, i, s.sol[i]);
        CHECK(s.over == 1 && sd_solved(&s), "sudoku: filling the solution wins");
        /* new puzzle differs */
        CHECK(sd_new(&t, SD_DIFF_EASY, 777) == 0, "sudoku: second puzzle generated");
        CHECK(memcmp(t.puzzle, s.puzzle, sizeof(s.puzzle)) != 0,
              "sudoku: a new puzzle differs from the previous one");
        /* save/load round-trip */
        CHECK(sd_save(&s, SD_SAVE_PATH) == 0, "sudoku: save writes the file");
        {
            sd_t u;
            memset(&u, 0, sizeof(u));
            CHECK(sd_load(&u, SD_SAVE_PATH) == 0, "sudoku: load reads the file");
            CHECK(memcmp(u.puzzle, s.puzzle, sizeof(s.puzzle)) == 0 &&
                  memcmp(u.board, s.board, sizeof(s.board)) == 0 &&
                  memcmp(u.sol, s.sol, sizeof(s.sol)) == 0 &&
                  u.difficulty == s.difficulty,
                  "sudoku: save/load round-trip restores puzzle + entries + solution");
        }
    }

    /* ================= sudoku UI ================= */
    {
        int cx, cy;
        card_centre(8, &cx, &cy);
        CHECK(cx >= 0, "sudoku UI: 益智游戏 card found again");
        if (cx >= 0) tap(cx, cy);
        CHECK(lv_scr_act() == scr_games, "sudoku UI: back to the select screen");
        lv_obj_t *card = find_btn_on(scr_games, "数独");
        CHECK(card != NULL, "sudoku UI: 数独 card found");
        if (card) {
            lv_area_t ar; lv_obj_get_coords(card, &ar);
            tap((ar.x1 + ar.x2) / 2, (ar.y1 + ar.y2) / 2);
        }
        CHECK(lv_scr_act() == scr_sudoku, "sudoku UI: tap on 数独 card opens the sudoku screen");
    }
    pump(10);
    {
        const sd_t *st = ui_sudoku_state();
        int givens = sd_givens_count(st);
        CHECK(givens >= 36 && givens <= 44, "sudoku UI: first puzzle is easy (36-44 givens)");
        /* tap an empty cell, then digit 5. */
        int empty = -1, i;
        for (i = 0; i < 81; i++) if (!st->puzzle[i] && !st->board[i]) { empty = i; break; }
        CHECK(empty >= 0, "sudoku UI: an empty cell exists");
        if (empty >= 0) {
            int ex = 24 + (empty % 9) * 44 + 22, ey = 56 + (empty / 9) * 44 + 22;
            tap(ex, ey);
            lv_obj_t *d5 = find_btn_at(scr_sudoku, 534, 214);   /* digit 5 pad key */
            CHECK(d5 != NULL, "sudoku UI: digit 5 button found");
            if (d5) {
                lv_area_t ar; lv_obj_get_coords(d5, &ar);
                tap((ar.x1 + ar.x2) / 2, (ar.y1 + ar.y2) / 2);
            }
            CHECK(ui_sudoku_state()->board[empty] == 5, "sudoku UI: digit fills the selected cell");
            lv_obj_t *erase = find_btn_on(scr_sudoku, "擦除");
            CHECK(erase != NULL, "sudoku UI: 擦除 button found");
            if (erase) {
                lv_area_t ar; lv_obj_get_coords(erase, &ar);
                tap((ar.x1 + ar.x2) / 2, (ar.y1 + ar.y2) / 2);
            }
            CHECK(ui_sudoku_state()->board[empty] == 0, "sudoku UI: 擦除 clears the cell");
            /* 提示 fills the first empty cell from the solution. */
            int first = -1;
            st = ui_sudoku_state();
            for (i = 0; i < 81; i++) if (!st->puzzle[i] && !st->board[i]) { first = i; break; }
            lv_obj_t *hint = find_btn_on(scr_sudoku, "提示");
            CHECK(hint != NULL, "sudoku UI: 提示 button found");
            if (hint) {
                lv_area_t ar; lv_obj_get_coords(hint, &ar);
                tap((ar.x1 + ar.x2) / 2, (ar.y1 + ar.y2) / 2);
            }
            st = ui_sudoku_state();
            CHECK(first >= 0 && st->board[first] == st->sol[first],
                  "sudoku UI: 提示 fills a cell with the solution value");
        }
        /* difficulty dropdown switch regenerates the puzzle. */
        {
            uint8_t prev[81];
            const sd_t *before = ui_sudoku_state();
            memcpy(prev, before->puzzle, sizeof(prev));
            lv_obj_t *dd = find_dd_at(scr_sudoku, 520, 56);
            CHECK(dd != NULL, "sudoku UI: difficulty dropdown found");
            if (dd) {
                lv_dropdown_set_selected(dd, 2);
                lv_event_send(dd, LV_EVENT_VALUE_CHANGED, NULL);
                pump(10);
            }
            st = ui_sudoku_state();
            CHECK(st->difficulty == SD_DIFF_HARD, "sudoku UI: difficulty switch selects 困难");
            int g2 = sd_givens_count(st);
            CHECK(g2 >= 22 && g2 <= 30, "sudoku UI: hard puzzle givens in [22,30]");
            CHECK(memcmp(st->puzzle, prev, sizeof(prev)) != 0,
                  "sudoku UI: difficulty switch changes the puzzle");
        }
        {
            lv_obj_t *back = find_btn_on(scr_sudoku, "返回菜单");
            int ok = 0;
            if (back) {
                lv_area_t ar; lv_obj_get_coords(back, &ar);
                ok = (ar.x1 == 662 && ar.y1 == 434);
            }
            CHECK(ok, "sudoku UI: back button is bottom-right (662,434)");
        }
    }

    printf(failures ? "GAMES TEST: %d FAILURES\n" : "GAMES TEST: all checks passed\n", failures);
    return failures ? 1 : 0;
}
