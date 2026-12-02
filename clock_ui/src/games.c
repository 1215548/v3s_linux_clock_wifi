/*
 * games.c -- v2.12: pure game logic for 五子棋 + 数独 (no LVGL).
 *
 * 五子棋 AI: one pattern scorer, three strength knobs (spec: if the
 * three levels cannot be separated cleanly, ship hardest only -- they
 * CAN be separated, see gm_ai_move):
 *   简单: take an immediate five, block the opponent's four, else pick
 *         randomly among the top 3 scored cells (may miss an open
 *         three -- the spec allows that).
 *   中等: take five, block four, else the single best-scored cell
 *         (threat-aware through the scorer, no lookahead).
 *   困难: immediate win/block first, else a 2-ply alpha-beta search
 *         over the top scored candidate cells (candidates = empty
 *         cells adjacent to stones, capped at 10; replies capped at 8).
 * The scorer is shared, so the easy/medium "must take five / must
 * block four" guarantees are structural, not tuned.
 *
 * 数独: randomised backtracking fills a full grid, then cells are
 * removed in random order while the puzzle keeps exactly one solution
 * (solution count capped at 2). Givens targets: 40 / 32 / 26.
 *
 * Save/load: plain JSON written with fprintf, parsed by scanning
 * integers after each key (no JSON parser dependency -- the files are
 * only ever read back by this code).
 */
#include "games.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <errno.h>

/* ================= 五子棋 ================= */

static int gm_in(int r, int c) { return r >= 0 && r < GM_N && c >= 0 && c < GM_N; }

/* run of `color` through (r,c) along (dr,dc), counting the candidate
 * stone at (r,c) itself as `color` (the caller passes an empty cell
 * it is evaluating, or an occupied one for win checks). */
static void gm_run(const gm_t *g, int r, int c, int dr, int dc, int color,
                   int *len, int *open)
{
    int n = 1, e = 0, i, rr, cc;
    for (i = 1; i < 5; i++) {
        rr = r + dr * i; cc = c + dc * i;
        if (!gm_in(rr, cc)) break;
        if (g->cell[rr][cc] == color) n++;
        else { if (g->cell[rr][cc] == GM_EMPTY) e++; break; }
    }
    for (i = 1; i < 5; i++) {
        rr = r - dr * i; cc = c - dc * i;
        if (!gm_in(rr, cc)) break;
        if (g->cell[rr][cc] == color) n++;
        else { if (g->cell[rr][cc] == GM_EMPTY) e++; break; }
    }
    *len = n;
    *open = e;
}

int gm_score_cell(const gm_t *g, int r, int c, int color)
{
    static const int dirs[4][2] = {{0, 1}, {1, 0}, {1, 1}, {1, -1}};
    int opp = (color == GM_BLACK) ? GM_WHITE : GM_BLACK;
    int atk = 0, def = 0, d;
    for (d = 0; d < 4; d++) {
        int len, open;
        gm_run(g, r, c, dirs[d][0], dirs[d][1], color, &len, &open);
        int s = 0;
        if (len >= 5) s = 1000000;
        else if (len == 4) s = (open == 2) ? 100000 : 10000;
        else if (len == 3) s = (open == 2) ? 5000 : 500;
        else if (len == 2) s = (open == 2) ? 500 : 100;
        else s = (open == 2) ? 50 : 10;
        if (s > atk) atk = s;
        gm_run(g, r, c, dirs[d][0], dirs[d][1], opp, &len, &open);
        s = 0;
        if (len >= 5) s = 1000000;
        else if (len == 4) s = (open == 2) ? 100000 : 10000;
        else if (len == 3) s = (open == 2) ? 5000 : 500;
        else if (len == 2) s = (open == 2) ? 500 : 100;
        else s = (open == 2) ? 50 : 10;
        if (s > def) def = s;
    }
    /* centre bonus breaks ties towards the middle (also makes the
     * empty-board first move the centre). */
    int cb = 14 - (abs(r - 7) + abs(c - 7));
    if (cb < 0) cb = 0;
    return atk + def + cb;
}

/* five in a row starting at (r,c) along (dr,dc), all `color`? */
static int gm_five_from(const gm_t *g, int r, int c, int dr, int dc, int color)
{
    int i;
    for (i = 0; i < 5; i++) {
        int rr = r + dr * i, cc = c + dc * i;
        if (!gm_in(rr, cc) || g->cell[rr][cc] != color) return 0;
    }
    return 1;
}

int gm_evaluate(const gm_t *g)
{
    static const int dirs[4][2] = {{0, 1}, {1, 0}, {1, 1}, {1, -1}};
    int r, c, d;
    for (r = 0; r < GM_N; r++) {
        for (c = 0; c < GM_N; c++) {
            int col = g->cell[r][c];
            if (col == GM_EMPTY) continue;
            for (d = 0; d < 4; d++) {
                if (gm_five_from(g, r, c, dirs[d][0], dirs[d][1], col))
                    return col;
            }
        }
    }
    return (g->moves >= GM_N * GM_N) ? GM_OVER_DRAW : GM_OVER_NONE;
}

void gm_new(gm_t *g, int mode, int difficulty, int player)
{
    memset(g, 0, sizeof(*g));
    g->mode = mode;
    g->difficulty = difficulty;
    g->player = player;
    g->turn = GM_BLACK;
    g->last_r = -1;
    g->last_c = -1;
    /* single mode, human plays white: the computer (black) opens. */
    if (mode == GM_MODE_SINGLE && player == GM_WHITE)
        gm_ai_move(g);
}

int gm_place(gm_t *g, int r, int c)
{
    if (g->over) return -2;
    if (!gm_in(r, c) || g->cell[r][c] != GM_EMPTY) return -1;
    g->cell[r][c] = (int8_t)g->turn;
    g->hist_r[g->moves] = (int8_t)r;
    g->hist_c[g->moves] = (int8_t)c;
    g->moves++;
    g->last_r = (int8_t)r;
    g->last_c = (int8_t)c;
    g->over = gm_evaluate(g);
    if (!g->over) g->turn = (g->turn == GM_BLACK) ? GM_WHITE : GM_BLACK;
    return 0;
}

static void gm_pop(gm_t *g)
{
    int r, c, was_over;
    if (g->moves <= 0) return;
    was_over = g->over;
    g->moves--;
    r = g->hist_r[g->moves];
    c = g->hist_c[g->moves];
    g->cell[r][c] = GM_EMPTY;
    /* a move that ended the game did NOT flip the turn (gm_place
     * only flips when the game continues), so popping it must not
     * flip either -- otherwise undo-after-win and the search's
     * unmake both leave the wrong side to move. */
    if (!was_over)
        g->turn = (g->turn == GM_BLACK) ? GM_WHITE : GM_BLACK;
    g->over = GM_OVER_NONE;
    if (g->moves > 0) {
        g->last_r = g->hist_r[g->moves - 1];
        g->last_c = g->hist_c[g->moves - 1];
    } else {
        g->last_r = -1;
        g->last_c = -1;
    }
}

int gm_undo(gm_t *g)
{
    int n = 0;
    if (g->moves <= 0) return 0;
    if (g->mode == GM_MODE_SINGLE) {
        /* pop until it is the human's turn again (a full round when
         * the AI just moved), but never more than 2 plies. */
        gm_pop(g);
        n = 1;
        if (g->moves > 0 && g->turn != g->player) {
            gm_pop(g);
            n = 2;
        }
    } else {
        gm_pop(g);
        n = 1;
    }
    return n;
}

/* empty cells within Chebyshev distance 2 of a stone (the whole
 * board when it is empty), scored for `color`, best-first, at most
 * `max` returned. All near cells are scored first, then sorted, then
 * truncated -- truncating during collection could drop the winning
 * or blocking cell in a crowded endgame. */
#define GM_CAND_MAX 225
typedef struct { int r, c, score; } gm_cand_t;
static int gm_candidates(const gm_t *g, int color, gm_cand_t *out, int max)
{
    gm_cand_t all[GM_CAND_MAX];
    int r, c, n = 0, i, j;
    if (g->moves == 0) {
        out[0].r = 7; out[0].c = 7;
        out[0].score = gm_score_cell(g, 7, 7, color);
        return 1;
    }
    for (r = 0; r < GM_N; r++) {
        for (c = 0; c < GM_N; c++) {
            int near = 0;
            if (g->cell[r][c] != GM_EMPTY) continue;
            for (i = -2; i <= 2 && !near; i++)
                for (j = -2; j <= 2; j++) {
                    int rr = r + i, cc = c + j;
                    if (gm_in(rr, cc) && g->cell[rr][cc] != GM_EMPTY) { near = 1; break; }
                }
            if (!near) continue;
            all[n].r = r; all[n].c = c;
            all[n].score = gm_score_cell(g, r, c, color);
            n++;
        }
    }
    /* insertion sort, best first (n is small) */
    for (i = 1; i < n; i++) {
        gm_cand_t t = all[i];
        j = i - 1;
        while (j >= 0 && all[j].score < t.score) { all[j + 1] = all[j]; j--; }
        all[j + 1] = t;
    }
    if (n > max) n = max;
    for (i = 0; i < n; i++) out[i] = all[i];
    return n;
}

/* best one-ply pattern score either side can reach on this board. */
static int gm_board_best(const gm_t *g, int color)
{
    gm_cand_t cand[GM_CAND_MAX];
    int n = gm_candidates(g, color, cand, GM_CAND_MAX);
    return (n > 0) ? cand[0].score : 0;
}

/* position value from `color`'s point of view (my best threat minus
 * the opponent's best threat). */
static int gm_position_value(const gm_t *g, int color)
{
    int opp = (color == GM_BLACK) ? GM_WHITE : GM_BLACK;
    return gm_board_best(g, color) - gm_board_best(g, opp);
}

/* 2-ply alpha-beta: `color` to move, `depth` plies left. Returns the
 * position value from `color`'s point of view (the side that started
 * the search). `root` is only used to keep the maximizing side fixed. */
static int gm_search(gm_t *g, int depth, int alpha, int beta, int root)
{
    int color = g->turn;
    int opp = (color == GM_BLACK) ? GM_WHITE : GM_BLACK;
    gm_cand_t cand[16];
    int n, i, best, v;
    (void)opp;
    if (g->over) {
        if (g->over == GM_OVER_DRAW) return 0;
        return (g->over == root) ? 1000000 : -1000000;
    }
    if (depth == 0) return gm_position_value(g, root);
    n = gm_candidates(g, color, cand, 10);
    if (n == 0) return 0;
    if (color == root) {
        best = -2000000;
        for (i = 0; i < n; i++) {
            gm_place(g, cand[i].r, cand[i].c);
            v = gm_search(g, depth - 1, alpha, beta, root);
            gm_pop(g);   /* single ply only: gm_undo() would pop a
                          * whole single-mode round and corrupt the
                          * search position. */
            if (v > best) best = v;
            if (best > alpha) alpha = best;
            if (alpha >= beta) break;
        }
        return best;
    }
    best = 2000000;
    for (i = 0; i < n; i++) {
        gm_place(g, cand[i].r, cand[i].c);
        v = gm_search(g, depth - 1, alpha, beta, root);
        gm_pop(g);
        if (v < best) best = v;
        if (best < beta) beta = best;
        if (alpha >= beta) break;
    }
    return best;
}

int gm_ai_move(gm_t *g)
{
    int me = g->turn;
    int opp = (me == GM_BLACK) ? GM_WHITE : GM_BLACK;
    gm_cand_t cand[GM_CAND_MAX];
    int n, i;
    if (g->over) return -1;
    n = gm_candidates(g, me, cand, GM_CAND_MAX);
    if (n == 0) return -1;

    /* every level: take an immediate five. */
    for (i = 0; i < n; i++) {
        if (cand[i].score >= 1000000) {
            gm_place(g, cand[i].r, cand[i].c);
            return 0;
        }
    }
    /* every level: block the opponent's four (a cell where the
     * opponent would complete five scores >= 10000 for the opponent
     * in the defence part of gm_score_cell; a genuine five-threat
     * scores 1000000+, so it always beats a mere attacking move). */
    {
        int bi = -1, bs = 0;
        for (i = 0; i < n; i++) {
            int def = gm_score_cell(g, cand[i].r, cand[i].c, opp);
            if (def >= 10000 && def > bs) { bs = def; bi = i; }
        }
        if (bi >= 0) {
            gm_place(g, cand[bi].r, cand[bi].c);
            return 0;
        }
    }

    if (g->difficulty == GM_DIFF_EASY) {
        /* top 3, random pick (may miss an open three -- allowed). */
        int top = (n < 3) ? n : 3;
        int pick = (top > 1) ? (rand() % top) : 0;
        gm_place(g, cand[pick].r, cand[pick].c);
        return 0;
    }
    if (g->difficulty == GM_DIFF_MEDIUM) {
        gm_place(g, cand[0].r, cand[0].c);
        return 0;
    }
    /* hard: 2-ply alpha-beta over the top 10 candidates. */
    {
        int top = (n < 10) ? n : 10;
        int best_i = 0, best_v = -2000000, alpha = -2000000, beta = 2000000;
        for (i = 0; i < top; i++) {
            int v;
            gm_place(g, cand[i].r, cand[i].c);
            v = gm_search(g, 1, alpha, beta, me);
            gm_pop(g);   /* single ply only (see gm_search) */
            if (v > best_v) { best_v = v; best_i = i; }
            if (v > alpha) alpha = v;
        }
        gm_place(g, cand[best_i].r, cand[best_i].c);
        return 0;
    }
}

/* ================= save/load (shared JSON helpers) ================= */

static void games_mkdir(void)
{
    mkdir(GAMES_DIR, 0755);
}

static void json_ints(FILE *f, const char *key, const int *v, int n)
{
    int i;
    fprintf(f, "\"%s\":[", key);
    for (i = 0; i < n; i++) fprintf(f, "%s%d", i ? "," : "", v[i]);
    fprintf(f, "]");
}

/* read the ints of "key":[...] into out (up to n); returns count. */
static int json_read_ints(const char *buf, const char *key, int *out, int n)
{
    char pat[64];
    const char *p;
    int i = 0;
    snprintf(pat, sizeof(pat), "\"%s\":[", key);
    p = strstr(buf, pat);
    if (!p) return 0;
    p += strlen(pat);
    while (i < n) {
        char *end;
        long v = strtol(p, &end, 10);
        if (end == p) break;
        out[i++] = (int)v;
        p = end;
        if (*p == ',') p++;
        else break;
    }
    return i;
}

static int json_read_int(const char *buf, const char *key, int dflt)
{
    char pat[64];
    const char *p;
    snprintf(pat, sizeof(pat), "\"%s\":", key);
    p = strstr(buf, pat);
    if (!p) return dflt;
    return (int)strtol(p + strlen(pat), NULL, 10);
}

static int read_file(const char *path, char *buf, size_t n)
{
    FILE *f = fopen(path, "r");
    size_t len;
    if (!f) return -1;
    len = fread(buf, 1, n - 1, f);
    fclose(f);
    buf[len] = '\0';
    return (int)len;
}

int gm_save(const gm_t *g, const char *path)
{
    FILE *f;
    int cells[GM_N * GM_N], hr[GM_N * GM_N], hc[GM_N * GM_N], i;
    games_mkdir();
    f = fopen(path, "w");
    if (!f) return -1;
    for (i = 0; i < GM_N * GM_N; i++) {
        cells[i] = g->cell[i / GM_N][i % GM_N];
        hr[i] = (i < g->moves) ? g->hist_r[i] : -1;
        hc[i] = (i < g->moves) ? g->hist_c[i] : -1;
    }
    fprintf(f, "{\"mode\":%d,\"difficulty\":%d,\"player\":%d,\"turn\":%d,"
               "\"moves\":%d,\"over\":%d,\"last_r\":%d,\"last_c\":%d,",
            g->mode, g->difficulty, g->player, g->turn,
            g->moves, g->over, g->last_r, g->last_c);
    json_ints(f, "cells", cells, GM_N * GM_N);
    fprintf(f, ",");
    json_ints(f, "hist_r", hr, GM_N * GM_N);
    fprintf(f, ",");
    json_ints(f, "hist_c", hc, GM_N * GM_N);
    fprintf(f, "}\n");
    fclose(f);
    return 0;
}

int gm_load(gm_t *g, const char *path)
{
    char buf[8192];
    int cells[GM_N * GM_N], hr[GM_N * GM_N], hc[GM_N * GM_N], i;
    if (read_file(path, buf, sizeof(buf)) < 0) return -1;
    memset(g, 0, sizeof(*g));
    g->mode = json_read_int(buf, "mode", GM_MODE_TWO);
    g->difficulty = json_read_int(buf, "difficulty", GM_DIFF_MEDIUM);
    g->player = json_read_int(buf, "player", GM_BLACK);
    g->turn = json_read_int(buf, "turn", GM_BLACK);
    g->moves = json_read_int(buf, "moves", 0);
    g->over = json_read_int(buf, "over", 0);
    g->last_r = (int8_t)json_read_int(buf, "last_r", -1);
    g->last_c = (int8_t)json_read_int(buf, "last_c", -1);
    if (json_read_ints(buf, "cells", cells, GM_N * GM_N) != GM_N * GM_N) return -1;
    if (json_read_ints(buf, "hist_r", hr, GM_N * GM_N) != GM_N * GM_N) return -1;
    if (json_read_ints(buf, "hist_c", hc, GM_N * GM_N) != GM_N * GM_N) return -1;
    for (i = 0; i < GM_N * GM_N; i++) {
        g->cell[i / GM_N][i % GM_N] = (int8_t)cells[i];
        g->hist_r[i] = (int8_t)hr[i];
        g->hist_c[i] = (int8_t)hc[i];
    }
    if (g->moves < 0 || g->moves > GM_N * GM_N) return -1;
    return 0;
}

/* ================= 数独 ================= */

const int sd_givens[3] = {40, 32, 26};

static int sd_row(int idx) { return idx / 9; }
static int sd_col(int idx) { return idx % 9; }
static int sd_box(int idx) { return (idx / 27) * 3 + (idx % 9) / 3; }

static int sd_val(const sd_t *s, int idx)
{
    return s->puzzle[idx] ? s->puzzle[idx] : s->board[idx];
}

int sd_conflict(const sd_t *s, int idx)
{
    int v = sd_val(s, idx), i;
    if (v == 0) return 0;
    for (i = 0; i < 9; i++) {
        int r = sd_row(idx) * 9 + i;
        int c = i * 9 + sd_col(idx);
        if (r != idx && sd_val(s, r) == v) return 1;
        if (c != idx && sd_val(s, c) == v) return 1;
    }
    {
        int br = (sd_row(idx) / 3) * 3, bc = (sd_col(idx) / 3) * 3, r, c;
        for (r = 0; r < 3; r++)
            for (c = 0; c < 3; c++) {
                int j = (br + r) * 9 + (bc + c);
                if (j != idx && sd_val(s, j) == v) return 1;
            }
    }
    return 0;
}

int sd_solved(const sd_t *s)
{
    int i;
    for (i = 0; i < 81; i++) {
        if (sd_val(s, i) == 0) return 0;
        if (sd_conflict(s, i)) return 0;
    }
    return 1;
}

int sd_set(sd_t *s, int idx, int v)
{
    if (idx < 0 || idx >= 81 || v < 0 || v > 9) return -2;
    if (s->puzzle[idx]) return -1;
    s->board[idx] = (uint8_t)v;
    if (v != 0 && sd_solved(s)) s->over = 1;
    else if (v == 0) s->over = 0;
    return 0;
}

int sd_hint(sd_t *s)
{
    int i;
    for (i = 0; i < 81; i++) {
        if (!s->puzzle[i] && !s->board[i]) {
            s->board[i] = s->sol[i];
            if (sd_solved(s)) s->over = 1;
            return i;
        }
    }
    return -1;
}

/* --- solver: backtracking, counts solutions up to `cap` --- */
static int sd_solve_rec(uint8_t *grid, int *count, int cap)
{
    int idx = -1, v, r, c, b, i, j;
    uint8_t used[10];
    if (*count >= cap) return 1;
    for (i = 0; i < 81; i++) {
        if (!grid[i]) { idx = i; break; }
    }
    if (idx < 0) { (*count)++; return (*count >= cap); }
    memset(used, 0, sizeof(used));
    r = sd_row(idx); c = sd_col(idx); b = sd_box(idx);
    for (i = 0; i < 9; i++) {
        used[grid[r * 9 + i]] = 1;
        used[grid[i * 9 + c]] = 1;
    }
    for (i = 0; i < 3; i++)
        for (j = 0; j < 3; j++)
            used[grid[(b / 3 * 3 + i) * 9 + (b % 3 * 3 + j)]] = 1;
    for (v = 1; v <= 9; v++) {
        if (used[v]) continue;
        grid[idx] = (uint8_t)v;
        if (sd_solve_rec(grid, count, cap)) { grid[idx] = 0; return 1; }
        grid[idx] = 0;
    }
    return 0;
}

int sd_count_solutions(const uint8_t *grid, int cap)
{
    uint8_t tmp[81];
    int count = 0;
    if (cap <= 0) return 0;
    memcpy(tmp, grid, sizeof(tmp));
    sd_solve_rec(tmp, &count, cap);
    return count;
}

/* fill a full valid grid: backtracking with shuffled number order. */
static int sd_fill_rec(uint8_t *grid, int idx)
{
    int nums[9], i, v, r, c, b, j;
    uint8_t used[10];
    if (idx >= 81) return 1;
    for (i = 0; i < 9; i++) nums[i] = i + 1;
    for (i = 8; i > 0; i--) { int k = rand() % (i + 1); int t = nums[i]; nums[i] = nums[k]; nums[k] = t; }
    memset(used, 0, sizeof(used));
    r = idx / 9; c = idx % 9; b = (r / 3) * 3 + c / 3;
    for (i = 0; i < 9; i++) {
        used[grid[r * 9 + i]] = 1;
        used[grid[i * 9 + c]] = 1;
    }
    for (i = 0; i < 3; i++)
        for (j = 0; j < 3; j++)
            used[grid[(b / 3 * 3 + i) * 9 + (b % 3 * 3 + j)]] = 1;
    for (i = 0; i < 9; i++) {
        v = nums[i];
        if (used[v]) continue;
        grid[idx] = (uint8_t)v;
        if (sd_fill_rec(grid, idx + 1)) return 1;
        grid[idx] = 0;
    }
    return 0;
}

int sd_new(sd_t *s, int difficulty, unsigned seed)
{
    uint8_t full[81];
    int order[81], i, givens, target;
    if (difficulty < 0 || difficulty > 2) difficulty = 0;
    memset(s, 0, sizeof(*s));
    s->difficulty = difficulty;
    srand(seed);
    memset(full, 0, sizeof(full));
    if (!sd_fill_rec(full, 0)) return -1;
    memcpy(s->sol, full, sizeof(full));
    memcpy(s->puzzle, full, sizeof(full));
    for (i = 0; i < 81; i++) order[i] = i;
    for (i = 80; i > 0; i--) { int k = rand() % (i + 1); int t = order[i]; order[i] = order[k]; order[k] = t; }
    target = sd_givens[difficulty];
    givens = 81;
    for (i = 0; i < 81 && givens > target; i++) {
        int idx = order[i];
        uint8_t save = s->puzzle[idx];
        s->puzzle[idx] = 0;
        if (sd_count_solutions(s->puzzle, 2) != 1) {
            s->puzzle[idx] = save;   /* removal breaks uniqueness: keep */
        } else {
            givens--;
        }
    }
    return 0;
}

int sd_save(const sd_t *s, const char *path)
{
    FILE *f;
    int puzzle[81], board[81], sol[81], i;
    games_mkdir();
    f = fopen(path, "w");
    if (!f) return -1;
    for (i = 0; i < 81; i++) {
        puzzle[i] = s->puzzle[i];
        board[i] = s->board[i];
        sol[i] = s->sol[i];
    }
    fprintf(f, "{\"difficulty\":%d,\"over\":%d,", s->difficulty, s->over);
    json_ints(f, "puzzle", puzzle, 81);
    fprintf(f, ",");
    json_ints(f, "board", board, 81);
    fprintf(f, ",");
    json_ints(f, "sol", sol, 81);
    fprintf(f, "}\n");
    fclose(f);
    return 0;
}

int sd_load(sd_t *s, const char *path)
{
    char buf[4096];
    int puzzle[81], board[81], sol[81];
    if (read_file(path, buf, sizeof(buf)) < 0) return -1;
    memset(s, 0, sizeof(*s));
    s->difficulty = json_read_int(buf, "difficulty", 0);
    s->over = json_read_int(buf, "over", 0);
    if (json_read_ints(buf, "puzzle", puzzle, 81) != 81) return -1;
    if (json_read_ints(buf, "board", board, 81) != 81) return -1;
    if (json_read_ints(buf, "sol", sol, 81) != 81) return -1;
    {
        int i;
        for (i = 0; i < 81; i++) {
            s->puzzle[i] = (uint8_t)puzzle[i];
            s->board[i] = (uint8_t)board[i];
            s->sol[i] = (uint8_t)sol[i];
        }
    }
    return 0;
}
