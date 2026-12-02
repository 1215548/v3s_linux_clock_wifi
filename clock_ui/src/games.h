/*
 * games.h -- v2.12: pure (LVGL-free) game logic for 五子棋 + 数独.
 * UI lives in ui_games.c; tests in test_games.c use this directly.
 * No threads, no LVGL, no file IO in the rules themselves; save/load
 * is plain JSON in games.c (paths below, under /data/games/).
 */
#ifndef GAMES_H
#define GAMES_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GAMES_DIR     "/data/games"
#define GM_SAVE_PATH  "/data/games/gomoku_save.json"
#define SD_SAVE_PATH  "/data/games/sudoku_save.json"

/* --- 五子棋 (15x15) --- */
#define GM_N 15
#define GM_EMPTY 0
#define GM_BLACK 1
#define GM_WHITE 2
#define GM_MODE_SINGLE 0   /* 单人对电脑 */
#define GM_MODE_TWO    1   /* 双人对弈 */
#define GM_DIFF_EASY   0
#define GM_DIFF_MEDIUM 1
#define GM_DIFF_HARD   2
#define GM_OVER_NONE 0
#define GM_OVER_DRAW 3

typedef struct {
    int8_t cell[GM_N][GM_N];   /* 0 empty, 1 black, 2 white */
    int turn;                  /* side to move: GM_BLACK / GM_WHITE */
    int mode;                  /* GM_MODE_* */
    int difficulty;            /* GM_DIFF_* (single mode) */
    int player;                /* human colour in single mode */
    int over;                  /* 0 playing, 1 black wins, 2 white wins, 3 draw */
    int moves;
    int8_t hist_r[GM_N * GM_N];
    int8_t hist_c[GM_N * GM_N];
    int8_t last_r, last_c;     /* last placed stone, -1 if none */
} gm_t;

void gm_new(gm_t *g, int mode, int difficulty, int player);
/* place a stone for the side to move: 0 ok, -1 occupied/out of range,
 * -2 game already over. */
int  gm_place(gm_t *g, int r, int c);
/* undo: two-player pops 1 ply; single pops a full round (AI + human)
 * when the last ply was the AI's, else 1 ply. Returns plies undone. */
int  gm_undo(gm_t *g);
/* 0 playing, 1 black wins, 2 white wins, 3 draw (board full). */
int  gm_evaluate(const gm_t *g);
/* heuristic score for `color` playing the empty cell (r, c).
 * Five = 1000000, open four = 100000, four = 10000, open three = 5000,
 * three = 500, open two = 500, two = 100, plus centre bonus. */
int  gm_score_cell(const gm_t *g, int r, int c, int color);
/* AI (side to move) places a stone: 0 ok, -1 no move possible. */
int  gm_ai_move(gm_t *g);
int  gm_save(const gm_t *g, const char *path);
int  gm_load(gm_t *g, const char *path);

/* --- 数独 (9x9) --- */
#define SD_N 9
#define SD_DIFF_EASY   0
#define SD_DIFF_MEDIUM 1
#define SD_DIFF_HARD   2
extern const int sd_givens[3];   /* target givens per difficulty: 40/32/26 */

typedef struct {
    uint8_t puzzle[81];   /* givens, 0 = empty */
    uint8_t board[81];    /* player entries, 0 = empty */
    uint8_t sol[81];      /* solution */
    int difficulty;       /* SD_DIFF_* */
    int over;             /* 1 = solved */
} sd_t;

/* generate a puzzle (unique solution) with the given difficulty;
 * seed drives the RNG (tests pass a fixed seed). */
int  sd_new(sd_t *s, int difficulty, unsigned seed);
/* number of solutions of `grid`, stopping as soon as `cap` is reached. */
int  sd_count_solutions(const uint8_t *grid, int cap);
/* 1 if the effective value at idx duplicates in its row/col/box. */
int  sd_conflict(const sd_t *s, int idx);
/* 1 if every cell is filled and nothing conflicts. */
int  sd_solved(const sd_t *s);
/* fill one empty cell from the solution; returns the index, or -1. */
int  sd_hint(sd_t *s);
/* set a player entry: 0 ok, -1 given cell (locked), -2 out of range.
 * v = 0 erases. Sets over=1 when the board becomes solved. */
int  sd_set(sd_t *s, int idx, int v);
int  sd_save(const sd_t *s, const char *path);
int  sd_load(sd_t *s, const char *path);

#ifdef __cplusplus
}
#endif
#endif /* GAMES_H */
