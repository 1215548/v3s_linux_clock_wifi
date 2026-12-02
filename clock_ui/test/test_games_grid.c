/* Host PIXEL test for v2.12.1 -- 益智游戏格线真的画出来没有.
 *
 * v2.12 板上实测：五子棋 15x15 格线、数独细格线 + 粗 3x3 宫线全都没画出来，
 * 而星位点、棋子、数字、外框都正常。v2.12 的 test_games 只查对象在不在、
 * 按钮能不能点，没有一项查像素，所以漏网。
 *
 * 本测试不用 dummy flush：flush 回调把每次刷出的区域真的写进一块
 * 800x480 的帧缓冲，然后在格线位置采样像素颜色断言。查的是实际画出
 * 的帧缓冲，不是对象属性。
 *
 * 根因（见 src/ui_games.c 注释 + README）：LVGL 8.3 的 lv_line_set_points
 * 只存指针、不拷贝点数组；gm_build_board()/sd_build_board() 传的是栈上
 * 局部数组 pts[2]，函数返回后栈被复用，画线时读到的全是垃圾坐标，
 * 线就画到屏外/退化成零长线了。星位点、棋子、边框、数字都把几何存在
 * 对象自己身上，所以不受影响。
 *
 * 采样点（都避开星位点、棋子、数字字形）：
 *   五子棋：棋盘容器 (16,48) 436x432，格点名义原点 (24,56)，格距 30。
 *     注意 LVGL 子对象相对父容器的内容区原点定位（父坐标 + 内边距 +
 *     边框宽），棋盘边框 2px，所以格线实际落在 (26,58) 原点：
 *     竖线 x=26+i*30，横线 y=58+r*30，颜色 0x8a7a5a。
 *     采样 y=221/341（两行交点之间，星位行 148/268/388 都避开）、
 *     x=189/339（两列交点之间，星位列 116/236/356 都避开）。
 *     容器高 432（v2.12.1 由 428 改来）就是为了让第 15 条横线
 *     （y=478）落在容器内（底边 479），不被裁掉。
 *     星位点中心在 (26+c*30, 58+r*30)，如中点 (236,268)。
 *   数独：棋盘 (24,56)，格 44。细线 = 格子边框色（v2.12.1 起 0x4a5d75，
 *     v2.12 是和底色一样的 0x1a2733，等于没画）；粗宫线 3px 0x8a97a8，
 *     竖线 x=156/288，横线 y=188/320。采样点都离相邻格子中心 >=12px，
 *     数字字形（半宽 <=8px）碰不到。
 *   阴性对照：五子棋格子正中 (189,221) 应是棋盘底色 0x1f1a14；
 *     数独格子内 (34,66) 应是格子底色 0x1a2733。防止“整屏都是线色”
 *     的假通过。
 *
 * Build: see test/run_asan.sh (same line as test_games). Run from the
 * tree root, under unshare tmpfs /data. Exit 0 = all checks pass.
 * 验收：本测试在 v2.12 代码上必须 FAIL，在 v2.12.1 上必须 PASS。 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "common.h"
#include "games.h"
#include "ui_games.h"

static int failures = 0;
#define CHECK(cond, msg) do { \
    if (cond) printf("PASS: %s\n", msg); \
    else { printf("FAIL: %s\n", msg); failures++; } \
} while (0)

/* real framebuffer: the flush callback really writes into this */
static lv_color_t fb[800 * 480];
static lv_color_t buf1[800 * 100];

static void real_flush(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *color_p)
{
    int w = lv_area_get_width(area);
    int x, y;
    for (y = area->y1; y <= area->y2; y++) {
        for (x = area->x1; x <= area->x2; x++) {
            fb[y * 800 + x] = color_p[(y - area->y1) * w + (x - area->x1)];
        }
    }
    lv_disp_flush_ready(drv);
}

static void pump(int n)
{
    for (int i = 0; i < n; i++) { lv_tick_inc(5); lv_timer_handler(); usleep(1000); }
}

/* pixel at (x,y): r/g/b, alpha ignored (opaque draws write 0xFF) */
static int px_is(int x, int y, uint8_t r, uint8_t g, uint8_t b)
{
    lv_color_t c = fb[y * 800 + x];
    if (c.ch.red == r && c.ch.green == g && c.ch.blue == b) return 1;
    printf("  pixel (%d,%d): got #%02x%02x%02x want #%02x%02x%02x\n",
           x, y, c.ch.red, c.ch.green, c.ch.blue, r, g, b);
    return 0;
}

int main(void)
{
    char msg[256];
    lv_init();
    static lv_disp_draw_buf_t draw_buf;
    lv_disp_draw_buf_init(&draw_buf, buf1, NULL, 800 * 100);
    static lv_disp_drv_t disp_drv;
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = 800; disp_drv.ver_res = 480;
    disp_drv.flush_cb = real_flush; disp_drv.draw_buf = &draw_buf;
    lv_disp_drv_register(&disp_drv);

    build_menu();
    ui_games_build();
    toast_init();

    /* ================= 五子棋：15x15 格线，0x8a7a5a ================= */
    ui_gomoku_show();
    pump(10);
    lv_refr_now(NULL);
    pump(5);
    {
        /* vertical lines x=26+i*30, sampled at y=221 and y=341 */
        static const int vi[5] = {0, 3, 7, 11, 14};
        static const int vy[2] = {221, 341};
        int i, j, ok = 1;
        for (i = 0; i < 5; i++)
            for (j = 0; j < 2; j++)
                if (!px_is(26 + vi[i] * 30, vy[j], 0x8a, 0x7a, 0x5a)) ok = 0;
        CHECK(ok, "gomoku grid: vertical lines visible (0x8a7a5a) at y=221/341");
        /* horizontal lines y=58+r*30, sampled at x=189 and x=339.
         * r=14 (y=478) is the line v2.12 clipped away entirely; with
         * the 432-tall container it coincides with the board's bottom
         * border (same colour), so the pixel check reads the visible
         * bottom edge of the grid either way. */
        static const int hr[5] = {0, 4, 7, 10, 14};
        static const int hx[2] = {189, 339};
        ok = 1;
        for (i = 0; i < 5; i++)
            for (j = 0; j < 2; j++)
                if (!px_is(hx[j], 58 + hr[i] * 30, 0x8a, 0x7a, 0x5a)) ok = 0;
        CHECK(ok, "gomoku grid: horizontal lines visible (0x8a7a5a) at x=189/339");
        /* negative control: cell centre (189,221) is plain board bg */
        CHECK(px_is(189, 221, 0x1f, 0x1a, 0x14),
              "gomoku grid: cell centre (189,221) is board bg 0x1f1a14 (not line colour)");
        /* star point still renders: (7,7) intersection (236,268) */
        CHECK(px_is(236, 268, 0x8a, 0x7a, 0x5a),
              "gomoku grid: centre star point (236,268) still renders");
        /* board border still renders: top edge (240,48) */
        CHECK(px_is(240, 48, 0x8a, 0x7a, 0x5a),
              "gomoku grid: board top border (240,48) still renders");
    }

    /* ================= 数独：细线 + 粗 3x3 宫线 ================= */
    ui_sudoku_show();
    pump(10);
    lv_refr_now(NULL);
    pump(5);
    {
        /* thin cell borders, 0x4a5d75: vertical boundaries x=24+c*44
         * (c=1,2,4,5,7,8 -- skip c=3,6 which are the thick box lines),
         * sampled mid-row; horizontal boundaries y=56+r*44
         * (r=1,2,4,5,7,8), sampled mid-column. */
        static const int tc[6] = {1, 2, 4, 5, 7, 8};
        static const int tr[6] = {1, 2, 4, 5, 7, 8};
        int i, ok = 1;
        for (i = 0; i < 6; i++)
            if (!px_is(24 + tc[i] * 44, 56 + 0 * 44 + 22, 0x4a, 0x5d, 0x75)) ok = 0;
        snprintf(msg, sizeof(msg), "sudoku grid: thin vertical cell lines visible (0x4a5d75)");
        CHECK(ok, msg);
        ok = 1;
        for (i = 0; i < 6; i++)
            if (!px_is(56 + 0 * 44 + 22, 56 + tr[i] * 44, 0x4a, 0x5d, 0x75)) ok = 0;
        snprintf(msg, sizeof(msg), "sudoku grid: thin horizontal cell lines visible (0x4a5d75)");
        CHECK(ok, msg);
        /* thick 3x3 box lines, 3px 0x8a97a8: x=156/288, y=188/320 */
        ok = px_is(156, 100, 0x8a, 0x97, 0xa8)
          && px_is(156, 250, 0x8a, 0x97, 0xa8)
          && px_is(156, 400, 0x8a, 0x97, 0xa8)
          && px_is(288, 100, 0x8a, 0x97, 0xa8)
          && px_is(288, 250, 0x8a, 0x97, 0xa8)
          && px_is(288, 400, 0x8a, 0x97, 0xa8);
        CHECK(ok, "sudoku grid: thick vertical box lines visible (0x8a97a8) at x=156/288");
        ok = px_is(112, 188, 0x8a, 0x97, 0xa8)
          && px_is(250, 188, 0x8a, 0x97, 0xa8)
          && px_is(330, 188, 0x8a, 0x97, 0xa8)
          && px_is(112, 320, 0x8a, 0x97, 0xa8)
          && px_is(250, 320, 0x8a, 0x97, 0xa8)
          && px_is(330, 320, 0x8a, 0x97, 0xa8);
        CHECK(ok, "sudoku grid: thick horizontal box lines visible (0x8a97a8) at y=188/320");
        /* negative control: cell (0,0) interior (34,66) is cell bg */
        CHECK(px_is(34, 66, 0x1a, 0x27, 0x33),
              "sudoku grid: cell interior (34,66) is cell bg 0x1a2733 (not line colour)");
    }

    printf(failures ? "GAMES GRID TEST: %d FAILURES\n" : "GAMES GRID TEST: all checks passed\n", failures);
    return failures ? 1 : 0;
}
