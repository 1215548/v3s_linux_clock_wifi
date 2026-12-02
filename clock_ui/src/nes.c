/* nes.c -- NES exit swipe (parent process only; InfoNES itself has no
 * exit path -- see ~/workspace/build/infones_exit_investigation.md).
 *
 * v2.2 -- ROOT CAUSE of the intermittent swipe (the v1.9 fix attempt
 * was aimed at the wrong cause). The v1.9 header comment claimed the
 * game grabs the touch device exclusively (EVIOCGRAB) so the parent
 * never sees the swipe. That is WRONG: InfoNES never opens any evdev
 * node (EVIOCGRAB appears 0 times in its binary), so there is nothing
 * to grab against. The real cause is the NS2009 driver's event order:
 * it reports BTN_TOUCH=1 BEFORE the first ABS_X/ABS_Y of the touch.
 * The old nes_swipe_exit() latched the swipe start (sx/sy) from lx/ly
 * at the moment BTN_TOUCH=1 arrived -- when no ABS had arrived yet,
 * so the start was (-1,-1), or the STALE end point of the previous
 * touch. The lift check `sy >= 0 && sy < 1200` then almost never held
 * (sy == -1, or sy == the previous touch's bottom y), so the swipe
 * usually did nothing -- and occasionally worked, when a previous
 * touch happened to end near the top. Intermittent, exactly as
 * reported on the board.
 *
 * Fix (investigation section 3): do NOT latch the start on
 * BTN_TOUCH=1. On press, only record down=1 and t0; latch sx/sy on
 * the FIRST ABS_X/ABS_Y received after the press, and track the
 * minimum y over the whole touch (miny). The swipe decision at lift
 * is: the touch visited the top zone (miny < 1200, about 107px) AND
 * the end is >1200 raw below the start (ly > sy + 1200, about 180px)
 * AND horizontal drift is small AND the whole touch took <1200ms.
 * Every lift logs one diagnostic line ([nes] swipe check: ...) so
 * the next board run proves the swipe path works instead of guessing.
 *
 * Exit stays SIGTERM + waitpid, with SIGKILL if the child is still
 * alive after 1s. The pre-fork EVIOCGRAB is KEPT: it has a real
 * side benefit (LVGL's evdev fd receives no events during the game,
 * so no stale touches are queued for after the game ends).
 * Thresholds use raw evdev values (calibration: xmin=224 xmax=3829
 * ymin=487 ymax=3698). */
#include "nes.h"
#include <sys/ioctl.h>


static int g_nes_touch_fd = -1;   /* held (grabbed) across the whole game */

/* Swipe start zone (raw y) and travel (raw) -- see the header comment. */
#define NES_SWIPE_TOP 1200
#define NES_SWIPE_DROP 1200
#define NES_SWIPE_DX 1200
#define NES_SWIPE_MAX_MS 1200

/* Core state machine: read input_events from fd until the child exits
 * (return 0) or a top-down swipe kills it (return 1). Split out of
 * nes_swipe_exit() so the host test can drive it with a pipe fed by a
 * synthetic event stream and a sleeper child. The caller owns fd, and
 * fd MUST be O_NONBLOCK (the touch device is opened that way): the
 * inner read() drain loop relies on read() returning -1/EAGAIN when
 * the fd is empty, and would block forever on a blocking fd. */
int nes_swipe_exit_fd(pid_t child, int fd)
{
    int down = 0, seen_x = 0, seen_y = 0;
    int sx = -1, sy = -1, lx = -1, ly = -1, miny = -1;
    long t0 = 0;
    int swiped = 0;
    while (1) {
        int st; pid_t r = waitpid(child, &st, WNOHANG);
        if (r == child) break;   /* game exited on its own */
        struct pollfd pfd = {.fd = fd, .events = POLLIN};
        if (poll(&pfd, 1, 50) <= 0) continue;
        struct input_event ev;
        while (read(fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
            if (ev.type == EV_ABS && ev.code == ABS_X) {
                /* v2.2: latch the start on the FIRST ABS after the
                 * press, not on BTN_TOUCH (the driver reports the
                 * key before the first ABS). */
                if (down && !seen_x) { sx = ev.value; seen_x = 1; }
                lx = ev.value;
            }
            if (ev.type == EV_ABS && ev.code == ABS_Y) {
                if (down && !seen_y) { sy = ev.value; seen_y = 1; }
                ly = ev.value;
                if (down && (miny < 0 || ev.value < miny)) miny = ev.value;
            }
            if (ev.type == EV_KEY && ev.code == BTN_TOUCH) {
                if (ev.value == 1 && !down) {
                    /* v2.2: only mark the press -- sx/sy are latched
                     * by the first ABS below. Latching them here
                     * would copy lx/ly, which are -1 or the previous
                     * touch's stale end point. */
                    down = 1; t0 = now_ms();
                    seen_x = 0; seen_y = 0;
                    sx = sy = lx = ly = -1; miny = -1;
                } else if (ev.value == 0 && down) {
                    down = 0;
                    long dt = now_ms() - t0;
                    /* miny <= sy always (the first ABS is in the min),
                     * so miny < TOP covers both "started at the top"
                     * and "visited the top, then came down". */
                    int top = seen_y && miny >= 0 && miny < NES_SWIPE_TOP;
                    int drop = seen_y && ly > sy + NES_SWIPE_DROP;
                    int dx_ok = !seen_x || abs(lx - sx) < NES_SWIPE_DX;
                    printf("[nes] swipe check: sy=%d ly=%d miny=%d dt=%ld top=%d drop=%d dx_ok=%d\n",
                           sy, ly, miny, dt, top, drop, dx_ok);
                    fflush(stdout);
                    if (top && drop && dx_ok && dt < NES_SWIPE_MAX_MS) {
                        kill(child, SIGTERM);
                        /* v2.2: the old code blocked in waitpid()
                         * forever -- a child ignoring SIGTERM hung
                         * the UI. Give it 1s, then SIGKILL. */
                        int wst; pid_t r2; long kt0 = now_ms();
                        while ((r2 = waitpid(child, &wst, WNOHANG)) == 0 &&
                               now_ms() - kt0 < 1000)
                            usleep(20 * 1000);
                        if (r2 == 0) {
                            kill(child, SIGKILL);
                            waitpid(child, &wst, 0);
                        }
                        printf("[nes] swipe top-down detected, game killed\n");
                        fflush(stdout);
                        swiped = 1;
                        return swiped;
                    }
                }
            }
        }
    }
    return swiped;
}

int nes_swipe_exit(pid_t child)
{
    int fd = g_nes_touch_fd;
    int owned = 0;
    if (fd < 0) {
        char dev[32] = "";
        if (!find_touch_device(dev, sizeof(dev))) snprintf(dev, sizeof(dev), "/dev/input/event2");
        fd = open(dev, O_RDONLY | O_NONBLOCK);
        if (fd < 0) { /* 没触摸设备：只等游戏自己退出 */
            int st; while (waitpid(child, &st, 0) < 0 && errno == EINTR) {}
            return 0;
        }
        owned = 1;
    }
    int swiped = nes_swipe_exit_fd(child, fd);
    if (g_nes_touch_fd >= 0) {
        ioctl(g_nes_touch_fd, EVIOCGRAB, 0);   /* release the grab */
        close(g_nes_touch_fd);
        g_nes_touch_fd = -1;
    } else if (owned) {
        close(fd);
    }
    return swiped;
}
void launch_nes(const char *rom)
{
    if (!file_exists(INFONES_PATH)) { printf("[nes] %s not found\n", INFONES_PATH); return; }
    printf("[nes] launching %s %s\n", INFONES_PATH, rom);
    fflush(stdout);
    /* v1.9/v2.2: grab the touch device BEFORE fork. (v2.2 correction:
     * NOT because InfoNES would grab it -- InfoNES never opens evdev
     * at all. The grab keeps LVGL's evdev fd from receiving events
     * during the game, so no touches queue up as stale input for
     * after the game ends. The parent reads swipes through this fd.) */
    char dev[32] = "";
    if (!find_touch_device(dev, sizeof(dev))) snprintf(dev, sizeof(dev), "/dev/input/event2");
    int tfd = open(dev, O_RDONLY | O_NONBLOCK);
    if (tfd >= 0) {
        if (ioctl(tfd, EVIOCGRAB, 1) == 0) {
            g_nes_touch_fd = tfd;
            printf("[nes] touch device %s grabbed for exit swipe\n", dev);
        } else {
            printf("[nes] EVIOCGRAB %s failed (%s), exit swipe may not work\n", dev, strerror(errno));
            close(tfd);
        }
    } else {
        printf("[nes] cannot open %s (%s), exit swipe unavailable\n", dev, strerror(errno));
    }
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) {
        /* 子进程：关掉不需要的 fd，直接跑游戏（游戏接管 /dev/fb0） */
        execl(INFONES_PATH, "InfoNES", rom, (char *)NULL);
        _exit(127);
    }
    if (pid < 0) {
        if (g_nes_touch_fd >= 0) { ioctl(g_nes_touch_fd, EVIOCGRAB, 0); close(g_nes_touch_fd); g_nes_touch_fd = -1; }
        return;
    }
    nes_swipe_exit(pid);
    /* 游戏结束：LVGL 缓冲还是旧的，强制整屏重绘 */
    lv_obj_invalidate(lv_scr_act());
    printf("[nes] back to UI\n");
}
