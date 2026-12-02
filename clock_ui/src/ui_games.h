/*
 * ui_games.h -- v2.12: 益智游戏 (10th ring-menu item).
 *
 * Three fixed-landscape screens (chat/weather precedent): a select
 * screen with two cards, a 五子棋 screen and a 数独 screen. The game
 * rules live in games.c; this file only builds widgets and wires
 * taps to the rules. Every widget sets FONT_CJK / FONT_MID
 * explicitly (v2.8 lesson).
 */
#ifndef UI_GAMES_H
#define UI_GAMES_H

#include "lvgl/lvgl.h"
#include "games.h"   /* gm_t / sd_t for the test hooks below */

#ifdef __cplusplus
extern "C" {
#endif

/* build all three screens once (main(), before toast_init so the
 * toast can attach its gesture handler to them). The sudoku puzzle
 * itself is generated lazily on first show (it costs a backtracking
 * generation; the boot path must not pay it). */
void ui_games_build(void);
/* menu dispatch entry points. */
void ui_games_show(void);
void ui_gomoku_show(void);
void ui_sudoku_show(void);
/* test hooks (test_games.c): read-only views of the live game state. */
const gm_t *ui_gomoku_state(void);
const sd_t *ui_sudoku_state(void);

#ifdef __cplusplus
}
#endif
#endif /* UI_GAMES_H */
