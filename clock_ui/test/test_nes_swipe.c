/* Host test for v2.2 (item 2) NES exit swipe -- no LVGL, no board.
 * Drives nes_swipe_exit_fd() with a pipe fed by a synthetic
 * input_event stream and a sleeper child (the "game"). The stream
 * reproduces the NS2009 driver order: BTN_TOUCH=1 BEFORE the first
 * ABS_X/ABS_Y. The same stream is also replayed through a replica of
 * the OLD latch logic (latch sx/sy from lx/ly at BTN_TOUCH=1): the
 * old logic must FAIL the NS2009-order streams, the new logic must
 * PASS them. Cases:
 *  - top swipe (BTN first, first ABS y=600, down to 2600): old 0, new 1
 *  - swipe starting at the very top edge (first ABS y=500): old 0, new 1
 *  - stale end point: a bottom tap (ends y=3000) then a top swipe --
 *    old latches the stale sy=3000 and fails; new latches the first
 *    ABS after the press (y=600) and passes
 *  - tap (no drop): old 0, new 0 (child exits on its own)
 *  - horizontal swipe (dx 1500): old 0, new 0
 *  - swipe starting at the bottom (miny 2000): old 0, new 0
 *  - slow swipe (lift 2s after press, dt > 1200ms): new 0 -- the lift
 *    is written by a forked writer after a sleep, so the function
 *    really measures the elapsed time
 * The diagnostic line "[nes] swipe check: ..." is printed per lift by
 * the code under test; the test asserts on return values, not logs.
 * Build: gcc -O1 -g -I. -Isrc test/test_nes_swipe.c $(ls src/*.c | grep -v main.c)
 *        $(find lvgl/src -name '*.c') lv_drivers/indev/evdev.c
 *        lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm
 * Exit 0 = all checks pass. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/wait.h>
#include <linux/input.h>
#include "nes.h"

static int failures = 0;
#define CHECK(cond, msg) do { \
    if (cond) printf("PASS: %s\n", msg); \
    else { printf("FAIL: %s\n", msg); failures++; } \
} while (0)

static struct input_event ev_abs_x(int v)
{ struct input_event e; memset(&e, 0, sizeof(e)); e.type = EV_ABS; e.code = ABS_X; e.value = v; return e; }
static struct input_event ev_abs_y(int v)
{ struct input_event e; memset(&e, 0, sizeof(e)); e.type = EV_ABS; e.code = ABS_Y; e.value = v; return e; }
static struct input_event ev_touch(int v)
{ struct input_event e; memset(&e, 0, sizeof(e)); e.type = EV_KEY; e.code = BTN_TOUCH; e.value = v; return e; }

/* Replica of the OLD (v1.9) latch logic: latch sx/sy from lx/ly at
 * BTN_TOUCH=1, decide at lift. Pure replay -- dt is 0 (no time
 * passes), so the old logic fails on sy, not on the time check. */
static int old_would_exit(const struct input_event *evs, int n)
{
    int down = 0, sx = -1, sy = -1, lx = -1, ly = -1;
    for (int i = 0; i < n; i++) {
        struct input_event ev = evs[i];
        if (ev.type == EV_ABS && ev.code == ABS_X) lx = ev.value;
        if (ev.type == EV_ABS && ev.code == ABS_Y) ly = ev.value;
        if (ev.type == EV_KEY && ev.code == BTN_TOUCH) {
            if (ev.value == 1 && !down) { down = 1; sx = lx; sy = ly; }
            else if (ev.value == 0 && down) {
                down = 0;
                if (sy >= 0 && sy < 1200 && ly > sy + 1200 && abs(lx - sx) < 1200) return 1;
            }
        }
    }
    return 0;
}

/* Run the NEW logic on a pre-written stream. The "game" child sleeps
 * `child_secs` then exits on its own (the return path for non-swipes);
 * a swipe kills it at once. Returns nes_swipe_exit_fd()'s value.
 * The pipe read end is O_NONBLOCK -- that is nes_swipe_exit_fd()'s
 * contract (the real touch fd is opened O_NONBLOCK); with a blocking
 * fd the inner read() drain loop would block forever once the
 * pre-written events are consumed. */
static int run_new(const struct input_event *evs, int n, int child_secs)
{
    int pfd[2];
    if (pipe(pfd) != 0) { perror("pipe"); return -1; }
    fcntl(pfd[0], F_SETFL, O_NONBLOCK);
    pid_t child = fork();
    if (child == 0) { sleep((unsigned)child_secs); _exit(0); }
    for (int i = 0; i < n; i++) {
        if (write(pfd[1], &evs[i], sizeof(evs[i])) != (ssize_t)sizeof(evs[i])) {
            perror("write"); break;
        }
    }
    /* keep the write end open during the call: closing it would make
     * poll() report EOF and the loop would spin until the child exits. */
    int r = nes_swipe_exit_fd(child, pfd[0]);
    close(pfd[0]); close(pfd[1]);
    /* the child is reaped by nes_swipe_exit_fd on both paths */
    return r;
}

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);   /* unbuffered: a hang's location stays visible */
    /* --- 1. NS2009-order top swipe --- */
    struct input_event top_swipe[] = {
        ev_touch(1),
        ev_abs_x(2000), ev_abs_y(600),
        ev_abs_x(2000), ev_abs_y(1200),
        ev_abs_x(2050), ev_abs_y(2000),
        ev_abs_x(2050), ev_abs_y(2600),
        ev_touch(0),
    };
    int n_top = (int)(sizeof(top_swipe) / sizeof(top_swipe[0]));
    CHECK(old_would_exit(top_swipe, n_top) == 0,
          "OLD logic FAILS the NS2009-order top swipe (sy latched as -1)");
    CHECK(run_new(top_swipe, n_top, 5) == 1,
          "NEW logic exits on the NS2009-order top swipe");

    /* --- 2. swipe starting at the very top edge (first ABS y=500) --- */
    struct input_event top_edge[] = {
        ev_touch(1),
        ev_abs_x(1000), ev_abs_y(500),
        ev_abs_x(1000), ev_abs_y(1500),
        ev_abs_x(1000), ev_abs_y(2500),
        ev_touch(0),
    };
    int n_edge = (int)(sizeof(top_edge) / sizeof(top_edge[0]));
    CHECK(old_would_exit(top_edge, n_edge) == 0,
          "OLD logic FAILS the top-edge swipe (sy latched as -1)");
    CHECK(run_new(top_edge, n_edge, 5) == 1,
          "NEW logic exits on the top-edge swipe");

    /* --- 3. stale end point: bottom tap, then a top swipe --- */
    struct input_event stale[] = {
        ev_touch(1),
        ev_abs_x(2000), ev_abs_y(3000),
        ev_touch(0),
        ev_touch(1),
        ev_abs_x(2000), ev_abs_y(600),
        ev_abs_x(2000), ev_abs_y(2000),
        ev_abs_x(2050), ev_abs_y(2600),
        ev_touch(0),
    };
    int n_stale = (int)(sizeof(stale) / sizeof(stale[0]));
    CHECK(old_would_exit(stale, n_stale) == 0,
          "OLD logic FAILS after a bottom tap (sy latched as stale 3000)");
    CHECK(run_new(stale, n_stale, 5) == 1,
          "NEW logic exits on the top swipe after a bottom tap");

    /* --- 4. tap: no drop, no exit --- */
    struct input_event tap[] = {
        ev_touch(1),
        ev_abs_x(2000), ev_abs_y(600),
        ev_abs_x(2000), ev_abs_y(620),
        ev_touch(0),
    };
    int n_tap = (int)(sizeof(tap) / sizeof(tap[0]));
    CHECK(old_would_exit(tap, n_tap) == 0, "OLD logic ignores a tap");
    CHECK(run_new(tap, n_tap, 2) == 0, "NEW logic ignores a tap (child exits on its own)");

    /* --- 5. horizontal swipe: dx too big, no exit --- */
    struct input_event horiz[] = {
        ev_touch(1),
        ev_abs_x(2000), ev_abs_y(600),
        ev_abs_x(3500), ev_abs_y(620),
        ev_touch(0),
    };
    int n_horiz = (int)(sizeof(horiz) / sizeof(horiz[0]));
    CHECK(old_would_exit(horiz, n_horiz) == 0, "OLD logic ignores a horizontal swipe");
    CHECK(run_new(horiz, n_horiz, 2) == 0, "NEW logic ignores a horizontal swipe");

    /* --- 6. swipe starting at the bottom: never at the top, no exit --- */
    struct input_event bottom[] = {
        ev_touch(1),
        ev_abs_x(2000), ev_abs_y(2000),
        ev_abs_x(2000), ev_abs_y(3500),
        ev_touch(0),
    };
    int n_bottom = (int)(sizeof(bottom) / sizeof(bottom[0]));
    CHECK(old_would_exit(bottom, n_bottom) == 0, "OLD logic ignores a bottom-start swipe");
    CHECK(run_new(bottom, n_bottom, 2) == 0, "NEW logic ignores a bottom-start swipe");

    /* --- 7. slow swipe: lift 2s after press, dt > 1200ms, no exit --- */
    {
        int pfd[2];
        if (pipe(pfd) != 0) { perror("pipe"); failures++; }
        else {
            fcntl(pfd[0], F_SETFL, O_NONBLOCK);   /* see run_new() */
            pid_t child = fork();
            if (child == 0) { sleep(4); _exit(0); }   /* the "game" */
            pid_t writer = fork();
            if (writer == 0) {
                close(pfd[0]);
                struct input_event press[] = {
                    ev_touch(1),
                    ev_abs_x(2000), ev_abs_y(600),
                    ev_abs_x(2000), ev_abs_y(1500),
                };
                for (size_t i = 0; i < sizeof(press) / sizeof(press[0]); i++)
                    (void)!write(pfd[1], &press[i], sizeof(press[i]));
                sleep(2);   /* dt > 1200ms before the lift */
                struct input_event lift[] = {
                    ev_abs_x(2000), ev_abs_y(2600),
                    ev_touch(0),
                };
                for (size_t i = 0; i < sizeof(lift) / sizeof(lift[0]); i++)
                    (void)!write(pfd[1], &lift[i], sizeof(lift[i]));
                close(pfd[1]);
                _exit(0);
            }
            int r = nes_swipe_exit_fd(child, pfd[0]);
            close(pfd[0]); close(pfd[1]);
            int wst; while (waitpid(writer, &wst, 0) < 0 && errno == EINTR) {}
            CHECK(r == 0, "NEW logic ignores a slow swipe (dt > 1200ms)");
        }
    }

    printf(failures ? "NES_SWIPE TEST: %d FAILURES\n" : "NES_SWIPE TEST: all checks passed\n", failures);
    return failures ? 1 : 0;
}
