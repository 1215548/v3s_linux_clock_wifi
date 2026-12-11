/* nes.c -- NES exit swipe (parent process only; FCEUX has no exit key
 * bound by default, so the parent kills it -- same as InfoNES before
 * v2.16).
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
 * ymin=487 ymax=3698).
 *
 * v2.16 -- emulator switched from InfoNES to FCEUX r4 (static, fbdev,
 * version stamp 2.6.6-fbdev-v3s-r4). launch_nes() now execs
 * /usr/bin/fceux with SDL_VIDEODRIVER=evdev (set in the game child
 * before execl; SDL scans /dev/input ONCE at SDL_Init, so nespad
 * must be up and its uinput keyboard visible BEFORE fceux starts --
 * see nes_wait_for_pad). nespad is started on game entry (no args:
 * default 500ms LED blink) and stopped on exit (SIGTERM + 1s +
 * SIGKILL, same pattern as the swipe kill). uinput.ko does not
 * survive a reboot: nes_ensure_uinput() insmods it when /dev/uinput
 * is missing; if the module is not found the game still starts (the
 * pad just does not work -- the module's real board path is still
 * unconfirmed, see README v2.16). The swipe exit logic itself is
 * unchanged (v2.2).
 *
 * v2.19 -- 游戏时音频 (audio settings): when g_audio_cfg.game_audio
 * is 1 and the music dir has at least one .mp3, launch_nes() starts
 * our own binary as `--play-mp3-shuffle <dir>` before FCEUX and
 * gives FCEUX SDL_AUDIODRIVER=dummy (the ALSA default device is
 * exclusive -- game sound and music cannot both open it). No songs
 * or a failed music fork falls back to plain game sound. The music
 * child is SIGTERM'd on every exit path, like the pad daemon.
 *
 * v2.21 -- launch_nes() stops MP3-screen manual playback
 * unconditionally before the game (mp3_stop_playback): it held
 * the exclusive ALSA device, so music kept playing over the
 * game under 游戏声音 and doubled with the shuffle child under
 * 音乐. Not resumed after the game. */
#include "nes.h"
#include "audio_config.h"   /* v2.19: g_audio_cfg.game_audio */
#include "audio_mp3.h"      /* v2.19: MP3_DIR + count for music mode */
#include "ui_mp3.h"         /* v2.21: stop manual playback pre-game */
#include <sys/ioctl.h>


static int g_nes_touch_fd = -1;   /* held (grabbed) across the whole game */

/* Swipe start zone (raw y) and travel (raw) -- see the header comment. */
#define NES_SWIPE_TOP 1200
#define NES_SWIPE_DROP 1200
#define NES_SWIPE_DX 1200
#define NES_SWIPE_MAX_MS 1200

/* v2.16: shell runner seam (default run_cmd). Host tests inject a
 * recorder via nes_set_shell() so the insmod command is observed
 * without running it -- same pattern as mode_sm_set_shell. */
static int (*nes_shell_fn)(const char *cmd) = run_cmd;
void nes_set_shell(int (*fn)(const char *cmd)) { nes_shell_fn = fn ? fn : run_cmd; }

/* v2.16: path overrides for host tests (env; unset on the board). */
static const char *nes_game_path(void)
{
    const char *p = getenv("NES_TEST_FCEUX_PATH");
    return (p && *p) ? p : FCEUX_PATH;
}
static const char *nes_pad_path(void)
{
    const char *p = getenv("NES_TEST_NESPAD_PATH");
    return (p && *p) ? p : NESPAD_PATH;
}
static const char *nes_uinput_dev(void)
{
    const char *p = getenv("NES_TEST_UINPUT_DEV");
    return (p && *p) ? p : UINPUT_DEV;
}
static const char *nes_uinput_ko(void)
{
    const char *p = getenv("NES_TEST_UINPUT_KO");
    return (p && *p) ? p : UINPUT_KO_PATH;
}
static const char *nes_input_dir(void)
{
    const char *p = getenv("NES_TEST_INPUT_DIR");
    return (p && *p) ? p : "/dev/input";
}
/* v2.19: music-mode overrides for host tests (env; unset on board). */
static const char *nes_music_dir(void)
{
    const char *p = getenv("NES_TEST_MUSIC_DIR");
    return (p && *p) ? p : MP3_DIR_NO_SLASH;
}
static const char *nes_music_exe(void)
{
    const char *p = getenv("NES_TEST_MUSIC_EXE");
    return (p && *p) ? p : NULL;   /* NULL = /proc/self/exe */
}

/* v2.16: SIGTERM, 1s grace, then SIGKILL; shared by the swipe kill
 * below and nes_stop_pad(). A child already reaped elsewhere
 * (waitpid -> ECHILD) counts as dead. */
void nes_kill_child(pid_t pid)
{
    if (pid <= 0) return;
    int st; pid_t r = waitpid(pid, &st, WNOHANG);
    if (r == pid) return;   /* already exited */
    if (r < 0) return;      /* ECHILD: already reaped */
    kill(pid, SIGTERM);
    long kt0 = now_ms();
    while ((r = waitpid(pid, &st, WNOHANG)) == 0 && now_ms() - kt0 < 1000)
        usleep(20 * 1000);
    if (r == 0) {
        kill(pid, SIGKILL);
        while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    }
}

/* v2.16: make sure /dev/uinput exists. A reboot loses uinput.ko, so
 * when the device is missing we try `insmod /ko_path/uinput.ko`.
 * Returns 1 if the device exists afterwards, 0 if not. 0 does NOT
 * block the game: nespad just cannot work without the device, and
 * the game still starts (touch swipe exit still works). */
int nes_ensure_uinput(void)
{
    const char *dev = nes_uinput_dev();
    if (access(dev, F_OK) == 0) {
        printf("[nes] uinput device %s present\n", dev);
        fflush(stdout);
        return 1;
    }
    const char *ko = nes_uinput_ko();
    printf("[nes] uinput device %s missing, trying insmod %s\n", dev, ko);
    fflush(stdout);
    if (!file_exists(ko)) {
        /* Board path unconfirmed (see README v2.16): log it plainly
         * so the next board run can report the real location. */
        printf("[nes] uinput module not found at %s; game will start without pad\n", ko);
        fflush(stdout);
        return 0;
    }
    char cmd[320];
    snprintf(cmd, sizeof(cmd), "insmod %s", ko);
    nes_shell_fn(cmd);
    if (access(dev, F_OK) == 0) {
        printf("[nes] uinput device %s appeared after insmod\n", dev);
        fflush(stdout);
        return 1;
    }
    printf("[nes] uinput device %s still missing after insmod; game will start without pad\n", dev);
    fflush(stdout);
    return 0;
}

/* v2.16: fork/exec nespad (no args: default 500ms LED blink, the
 * production form -- no -v). Returns the daemon pid, or -1. */
pid_t nes_start_pad(void)
{
    const char *pad = nes_pad_path();
    if (!file_exists(pad)) {
        printf("[nes] %s not found, game will start without pad\n", pad);
        fflush(stdout);
        return -1;
    }
    pid_t pid = fork();
    if (pid == 0) {
        /* Daemon child: it never needs the grabbed touch fd. */
        if (g_nes_touch_fd >= 0) close(g_nes_touch_fd);
        execl(pad, "nespad", (char *)NULL);
        _exit(127);
    }
    if (pid < 0) {
        printf("[nes] fork nespad failed (%s)\n", strerror(errno));
        fflush(stdout);
        return -1;
    }
    printf("[nes] nespad started (pid %d)\n", (int)pid);
    fflush(stdout);
    return pid;
}

/* v2.16: stop the pad daemon: SIGTERM, 1s grace, then SIGKILL. */
void nes_stop_pad(pid_t pad)
{
    if (pad <= 0) return;
    printf("[nes] stopping nespad (pid %d)\n", (int)pad);
    fflush(stdout);
    nes_kill_child(pad);
}

/* v2.19: fork/exec our own binary in --play-mp3-shuffle mode
 * (ui_mp3.c pattern: /proc/self/exe, execlp fallback). Returns the
 * child pid, or -1. Failure never blocks the game. */
static pid_t nes_start_music(const char *dir)
{
    const char *exe = nes_music_exe();
    char self[512];
    pid_t pid;
    if (!exe) {
        ssize_t k = readlink("/proc/self/exe", self, sizeof(self) - 1);
        if (k > 0) { self[k] = 0; exe = self; }
    }
    pid = fork();
    if (pid == 0) {
        if (g_nes_touch_fd >= 0) close(g_nes_touch_fd);
        if (exe)
            execl(exe, exe, "--play-mp3-shuffle", dir, (char *)NULL);
        else
            execlp("v3s_clock_ui", "v3s_clock_ui",
                   "--play-mp3-shuffle", dir, (char *)NULL);
        _exit(127);
    }
    if (pid < 0) {
        printf("[nes] fork music player failed (%s), game sound instead\n",
               strerror(errno));
        fflush(stdout);
        return -1;
    }
    printf("[nes] music shuffle started (pid %d, dir %s)\n", (int)pid, dir);
    fflush(stdout);
    return pid;
}

/* v2.19: stop the music child: SIGTERM, 1s grace, then SIGKILL
 * (the child handles SIGTERM cleanly and exits at once). */
static void nes_stop_music(pid_t music)
{
    if (music <= 0) return;
    printf("[nes] stopping music shuffle (pid %d)\n", (int)music);
    fflush(stdout);
    nes_kill_child(music);
}

/* v2.16: how many /dev/input/event* nodes exist right now. */
static int nes_count_event_nodes(void)
{
    DIR *d = opendir(nes_input_dir());
    if (!d) return -1;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL)
        if (strncmp(e->d_name, "event", 5) == 0) n++;
    closedir(d);
    return n;
}

/* v2.16: wait until nespad's uinput keyboard shows up as a new
 * /dev/input/event* node (or timeout_ms passes, or the daemon dies).
 * SDL scans the input devices ONCE at SDL_Init, so starting fceux
 * before the pad device exists would leave the game with no buttons
 * for the whole run (the r2 standalone-test race). Default 1000ms;
 * NES_TEST_PAD_WAIT_MS overrides it (0 = skip the wait, host tests).
 * A timeout is NOT fatal: the game starts anyway. */
static void nes_wait_for_pad(pid_t pad, int timeout_ms)
{
    if (pad <= 0 || timeout_ms <= 0) return;
    int before = nes_count_event_nodes();
    if (before < 0) return;   /* cannot observe the dir: proceed */
    long t0 = now_ms();
    while (now_ms() - t0 < timeout_ms) {
        int st; pid_t r = waitpid(pad, &st, WNOHANG);
        if (r == pad) {
            printf("[nes] nespad exited early during pad wait\n");
            fflush(stdout);
            return;
        }
        if (r < 0 && errno == ECHILD) return;   /* reaped elsewhere */
        if (nes_count_event_nodes() > before) {
            printf("[nes] pad device appeared after %ldms\n", now_ms() - t0);
            fflush(stdout);
            return;
        }
        usleep(50 * 1000);
    }
    printf("[nes] pad device not seen after %dms, starting game anyway\n", timeout_ms);
    fflush(stdout);
}

static void nes_release_grab(void)
{
    if (g_nes_touch_fd >= 0) {
        ioctl(g_nes_touch_fd, EVIOCGRAB, 0);
        close(g_nes_touch_fd);
        g_nes_touch_fd = -1;
    }
}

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
                        /* v2.16: shared SIGTERM + 1s + SIGKILL helper
                         * (the old code had this loop inline here). */
                        nes_kill_child(child);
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
        nes_release_grab();
    } else if (owned) {
        close(fd);
    }
    return swiped;
}
void launch_nes(const char *rom)
{
    const char *emu = nes_game_path();
    if (!file_exists(emu)) { printf("[nes] %s not found\n", emu); fflush(stdout); return; }
    printf("[nes] launching %s %s\n", emu, rom);
    fflush(stdout);
    /* v1.9/v2.2: grab the touch device BEFORE fork. (v2.2 correction:
     * NOT because the emulator would grab it -- neither InfoNES nor
     * FCEUX grabs the touch device (FCEUX's SDL opens evdev nodes
     * read-only). The grab keeps LVGL's evdev fd from receiving
     * events during the game, so no touches queue up as stale input
     * for after the game ends. The parent reads swipes through this
     * fd; with the grab active the emulator's SDL gets no touch
     * events from it.) */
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
    /* v2.16: uinput first (reboot loses the module), then the pad
     * daemon, then the game. Neither failure blocks the game. */
    nes_ensure_uinput();
    pid_t pad = nes_start_pad();
    if (pad > 0) {
        int wait_ms = 1000;
        const char *w = getenv("NES_TEST_PAD_WAIT_MS");
        if (w && *w) wait_ms = atoi(w);
        nes_wait_for_pad(pad, wait_ms);
    }
    /* v2.21: stop manual MP3-screen playback unconditionally
     * before the game starts, whichever game_audio setting is
     * in force. The manual --play-mp3 child holds the exclusive
     * ALSA device: with 游戏声音 it kept playing over the game
     * (and the game got no sound); with 音乐 the shuffle child
     * below would be a second player. The stop is synchronous
     * (kill + reap), so the device is free before either the
     * shuffle child or FCEUX opens it. Not resumed after. */
    mp3_stop_playback();
    /* v2.19: 游戏时音频 = 音乐 -> shuffle-play the MP3 dir during
     * the game and start FCEUX silent (SDL_AUDIODRIVER=dummy), so
     * the game never grabs the exclusive ALSA device. No songs (or
     * the music child fails to start) -> plain game sound, never
     * enforced silence. Volume/mute/DAC are mixer-global and apply
     * to the music exactly as they did to the game. */
    pid_t music = -1;
    if (g_audio_cfg.game_audio == 1) {
        const char *mdir = nes_music_dir();
        int n = audio_mp3_count_dir(mdir);
        if (n > 0) {
            music = nes_start_music(mdir);
        } else {
            printf("[nes] game_audio=music but no mp3 in %s, game sound instead\n",
                   mdir);
            fflush(stdout);
        }
    }
    pid_t pid = fork();
    if (pid == 0) {
        /* 子进程：关掉不需要的 fd，直接跑游戏（游戏接管 /dev/fb0） */
        if (g_nes_touch_fd >= 0) close(g_nes_touch_fd);
        /* v2.16: FCEUX reads input through SDL's evdev driver. Do
         * NOT set SDL_EVDEV_DEVICES: the event number changes every
         * boot (nespad's uinput node is event3, event6, ...), and
         * the standalone test proved auto-scan finds the pad
         * keyboard by itself. */
        setenv("SDL_VIDEODRIVER", "evdev", 1);
        if (music > 0)
            setenv("SDL_AUDIODRIVER", "dummy", 1);
        execl(emu, "fceux", rom, (char *)NULL);
        _exit(127);
    }
    if (pid < 0) {
        nes_stop_music(music);
        nes_stop_pad(pad);
        nes_release_grab();
        return;
    }
    nes_swipe_exit(pid);
    /* 游戏结束：先停音乐和手柄守护（SIGTERM + 1s + SIGKILL），再回 UI */
    nes_stop_music(music);
    nes_stop_pad(pad);
    /* 游戏结束：LVGL 缓冲还是旧的，强制整屏重绘 */
    lv_obj_invalidate(lv_scr_act());
    printf("[nes] back to UI\n");
    fflush(stdout);
}
