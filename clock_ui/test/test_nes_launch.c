/* Host test for v2.16 FCEUX integration (launch_nes) -- no board, no
 * real emulator. Drives launch_nes() with FAKE fceux/nespad shell
 * scripts (env overrides NES_TEST_FCEUX_PATH / NES_TEST_NESPAD_PATH)
 * and a fake shell recorder (nes_set_shell) for the insmod command.
 * The fake fceux records its argv + SDL_VIDEODRIVER and exits at
 * once; the fake nespad records its argv, creates an event node in
 * the fake input dir (NES_TEST_INPUT_DIR), traps SIGTERM into a
 * marker file, and sleeps until killed. Cases:
 *  1. uinput device present -> ensure returns 1, no shell call.
 *  2. uinput missing + .ko present -> insmod attempted exactly once
 *     with `insmod <ko>`; the game still launches (device stays
 *     missing -- the fake shell creates nothing).
 *  3. uinput missing + .ko missing -> no shell call; game launches.
 *  4. full launch: fceux got the ROM path as $1 and
 *     SDL_VIDEODRIVER=evdev; nespad got NO args at all (nargs 0,
 *     no -v); the pad-ready wait returned early (event node
 *     appeared); nespad got SIGTERM and was reaped
 *     (kill(pid,0) == ESRCH). (A #! script sees the script path as
 *     $0 and the execl argv[0] is NOT observable from inside it --
 *     verified by probe: execl("fceux", rom) gives the script
 *     $@ == "<rom>", nargs 1 -- so the argv[0] check is the ROM
 *     path + nargs, not the literal string "fceux".)
 *  5. fceux missing -> launch returns at once, nespad never started.
 *  6. nespad missing -> game still launches (fceux marker written).
 *  7. nes_kill_child on an already-dead child + nes_stop_pad(-1)
 *     do not hang.
 * Build: gcc -O1 -g -I. -Isrc test/test_nes_launch.c $(ls src/*.c |
 * grep -v main.c) $(find lvgl/src -name '*.c')
 * lv_drivers/indev/evdev.c lv_font_gb2312_16.c lv_font_gb2312_28.c
 * -lpthread -lm <curl lib>   (same line as test_nes_swipe in
 * run_asan.sh). Exit 0 = all checks pass. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <signal.h>
#include <limits.h>
#include <time.h>
#include "nes.h"
#include "ui_mp3.h"        /* v2.21 manual-playback stop */
#include "audio_config.h"  /* g_audio_cfg.game_audio */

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

/* --- fake shell recorder (insmod observer) --- */
static char g_shell_cmds[8][512];
static int g_shell_n = 0;
static int fake_shell(const char *cmd)
{
    if (g_shell_n < 8) { snprintf(g_shell_cmds[g_shell_n], sizeof(g_shell_cmds[0]), "%s", cmd); g_shell_n++; }
    printf("[fake-shell] %s\n", cmd);
    return 0;
}

/* --- small helpers --- */
static void write_file(const char *path, const char *content)
{
    FILE *f = fopen(path, "w");
    if (f) { fputs(content, f); fclose(f); }
}
static int file_has(const char *path, const char *needle)
{
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char buf[4096];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = 0;
    return strstr(buf, needle) != NULL;
}
static long now_ms_test(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static char g_tmp[PATH_MAX];

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    snprintf(g_tmp, sizeof(g_tmp), "/tmp/nes_launch_XXXXXX");
    if (!mkdtemp(g_tmp)) { perror("mkdtemp"); return 1; }
    char input_dir[PATH_MAX], fceux_sh[PATH_MAX], nespad_sh[PATH_MAX];
    char fceux_mk[PATH_MAX], pad_mk[PATH_MAX], ko_file[PATH_MAX], dev_file[PATH_MAX];
    snprintf(input_dir, sizeof(input_dir), "%s/input", g_tmp);
    snprintf(fceux_sh, sizeof(fceux_sh), "%s/fake_fceux", g_tmp);
    snprintf(nespad_sh, sizeof(nespad_sh), "%s/fake_nespad", g_tmp);
    snprintf(fceux_mk, sizeof(fceux_mk), "%s/fceux.marker", g_tmp);
    snprintf(pad_mk, sizeof(pad_mk), "%s/pad.marker", g_tmp);
    snprintf(ko_file, sizeof(ko_file), "%s/uinput.ko", g_tmp);
    snprintf(dev_file, sizeof(dev_file), "%s/uinput", g_tmp);
    mkdir(input_dir, 0755);
    write_file(dev_file, "x");   /* placeholder; removed per-case below */
    unlink(dev_file);

    /* fake input dir starts with one node (event0); the fake nespad
     * creates event1 on start, which the pad-ready wait must see. */
    char ev0[PATH_MAX];
    snprintf(ev0, sizeof(ev0), "%s/event0", input_dir);
    write_file(ev0, "");

    /* fake fceux: record argv + env, exit at once. execl passes
     * argv[0]="fceux", argv[1]=rom; a #! script sees $0=script
     * path and $@="<rom>" (nargs 1) -- see the header note. */
    char fceux_src[2048];
    snprintf(fceux_src, sizeof(fceux_src),
        "#!/bin/sh\n"
        "echo \"args: $@\" >> \"%s\"\n"
        "echo \"nargs: $#\" >> \"%s\"\n"
        "echo \"SDL_VIDEODRIVER=$SDL_VIDEODRIVER\" >> \"%s\"\n"
        "exit 0\n", fceux_mk, fceux_mk, fceux_mk);
    write_file(fceux_sh, fceux_src);

    /* fake nespad: record argv + pid, create the event node, trap
     * SIGTERM into the marker, sleep until killed. The 0.3s delay
     * before creating the node matters: launch_nes() snapshots the
     * node count AFTER fork, so the node must appear AFTER that
     * snapshot or the wait sees nothing new and times out. */
    char pad_src[2048];
    snprintf(pad_src, sizeof(pad_src),
        "#!/bin/sh\n"
        "echo \"pid=$$\" >> \"%s\"\n"
        "echo \"args: $@\" >> \"%s\"\n"
        "echo \"nargs: $#\" >> \"%s\"\n"
        "sleep 0.3\n"
        "touch \"%s/event1\"\n"
        "trap 'echo TERM >> \"%s\"; exit 0' TERM\n"
        "while true; do sleep 0.1; done\n",
        pad_mk, pad_mk, pad_mk, input_dir, pad_mk);
    write_file(nespad_sh, pad_src);
    chmod(fceux_sh, 0755);
    chmod(nespad_sh, 0755);

    /* LVGL: launch_nes() ends with lv_obj_invalidate(lv_scr_act()),
     * so a dummy display must be registered (test_wp_auto.c pattern). */
    lv_init();
    static lv_disp_draw_buf_t draw_buf;
    lv_disp_draw_buf_init(&draw_buf, buf1, NULL, 800 * 100);
    static lv_disp_drv_t disp_drv;
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = 800; disp_drv.ver_res = 480;
    disp_drv.flush_cb = dummy_flush; disp_drv.draw_buf = &draw_buf;
    lv_disp_drv_register(&disp_drv);

    nes_set_shell(fake_shell);
    const char *rom = "/tmp/nes_launch_test.nes";
    write_file(rom, "fake rom");

    /* --- 1. uinput device present: no shell call --- */
    setenv("NES_TEST_UINPUT_DEV", dev_file, 1);
    write_file(dev_file, "x");
    g_shell_n = 0;
    CHECK(nes_ensure_uinput() == 1, "ensure_uinput: device present -> 1");
    CHECK(g_shell_n == 0, "ensure_uinput: device present -> no insmod");
    unlink(dev_file);

    /* --- 2. uinput missing + .ko present: insmod once, game launches --- */
    setenv("NES_TEST_UINPUT_KO", ko_file, 1);
    write_file(ko_file, "fake ko");
    g_shell_n = 0;
    CHECK(nes_ensure_uinput() == 0, "ensure_uinput: device still missing after fake insmod -> 0");
    CHECK(g_shell_n == 1, "ensure_uinput: .ko present -> exactly one shell call");
    {
        char want[600];
        snprintf(want, sizeof(want), "insmod %s", ko_file);
        CHECK(g_shell_n == 1 && strcmp(g_shell_cmds[0], want) == 0,
              "ensure_uinput: insmod command is exactly `insmod <ko>`");
    }

    /* --- 3. uinput missing + .ko missing: no shell call --- */
    unlink(ko_file);
    g_shell_n = 0;
    CHECK(nes_ensure_uinput() == 0, "ensure_uinput: .ko missing -> 0");
    CHECK(g_shell_n == 0, "ensure_uinput: .ko missing -> no insmod attempted");

    /* --- 4. full launch: env, args, pad wait, SIGTERM + reap --- */
    setenv("NES_TEST_FCEUX_PATH", fceux_sh, 1);
    setenv("NES_TEST_NESPAD_PATH", nespad_sh, 1);
    setenv("NES_TEST_INPUT_DIR", input_dir, 1);
    setenv("NES_TEST_PAD_WAIT_MS", "1000", 1);
    unlink(fceux_mk); unlink(pad_mk);
    long t0 = now_ms_test();
    launch_nes(rom);
    long dt = now_ms_test() - t0;
    CHECK(file_has(fceux_mk, "args: /tmp/nes_launch_test.nes"),
          "launch: fceux got the ROM path as $1");
    CHECK(file_has(fceux_mk, "nargs: 1"),
          "launch: fceux got exactly one arg (the ROM path)");
    CHECK(file_has(fceux_mk, "SDL_VIDEODRIVER=evdev"),
          "launch: game child had SDL_VIDEODRIVER=evdev");
    CHECK(file_has(pad_mk, "nargs: 0"),
          "launch: nespad started with zero args (no -v)");
    CHECK(!file_has(pad_mk, "-v"),
          "launch: nespad args contain no -v");
    CHECK(dt < 800,
          "launch: pad-ready wait returned early (event node seen, no 1s timeout)");
    CHECK(file_has(pad_mk, "TERM"),
          "launch: nespad received SIGTERM on game exit");
    {
        /* nespad must be reaped, not left a zombie: kill(pid,0)
         * succeeds on a zombie, fails ESRCH once reaped. */
        int pad_pid = -1;
        FILE *f = fopen(pad_mk, "r");
        if (f) {
            char line[256];
            while (fgets(line, sizeof(line), f))
                if (sscanf(line, "pid=%d", &pad_pid) == 1) break;
            fclose(f);
        }
        CHECK(pad_pid > 0, "launch: pad marker recorded the daemon pid");
        if (pad_pid > 0) {
            errno = 0;
            int r = kill(pad_pid, 0);
            CHECK(r != 0 && errno == ESRCH, "launch: nespad reaped (no zombie left)");
        }
    }

    /* --- 5. fceux missing: launch returns at once, pad never started --- */
    setenv("NES_TEST_FCEUX_PATH", "/tmp/nes_launch_no_such_fceux", 1);
    setenv("NES_TEST_PAD_WAIT_MS", "0", 1);
    unlink(pad_mk);
    launch_nes(rom);
    CHECK(!file_has(pad_mk, "pid="),
          "launch: fceux missing -> nespad never started");

    /* --- 6. nespad missing: game still launches --- */
    setenv("NES_TEST_FCEUX_PATH", fceux_sh, 1);
    setenv("NES_TEST_NESPAD_PATH", "/tmp/nes_launch_no_such_nespad", 1);
    unlink(fceux_mk); unlink(pad_mk);
    launch_nes(rom);
    CHECK(file_has(fceux_mk, "args: /tmp/nes_launch_test.nes"),
          "launch: nespad missing -> game still starts");
    CHECK(!file_has(pad_mk, "pid="),
          "launch: nespad missing -> no pad marker");

    /* --- 7. kill helpers do not hang --- */
    {
        pid_t c = fork();
        if (c == 0) _exit(0);
        int wst; while (waitpid(c, &wst, 0) < 0 && errno == EINTR) {}
        long k0 = now_ms_test();
        nes_kill_child(c);   /* already dead + reaped */
        nes_stop_pad(-1);    /* no-op */
        nes_stop_pad(0);     /* no-op */
        CHECK(now_ms_test() - k0 < 500, "kill helpers: dead pid / invalid pid return fast");
    }
    {
        pid_t sleeper = fork();
        if (sleeper == 0) { sleep(30); _exit(0); }
        long k0 = now_ms_test();
        nes_stop_pad(sleeper);   /* SIGTERM -> must die well under 1s */
        long kdt = now_ms_test() - k0;
        errno = 0;
        int r = kill(sleeper, 0);
        CHECK(r != 0 && errno == ESRCH && kdt < 900,
              "kill helpers: live sleeper SIGTERMed + reaped fast");
    }


    /* --- 8/9. v2.21: entering a game stops manual MP3-screen
     * playback unconditionally. Fake manual player = adopted
     * sleeper script trapping SIGTERM into a sequence marker;
     * fake shuffle exe records its start into the same marker,
     * so ordering (manual stopped BEFORE shuffle starts = never
     * two players) is directly observable. --- */
    {
        char seq_mk[PATH_MAX], manual_sh[PATH_MAX], shuffle_sh[PATH_MAX];
        char fceux_slow[PATH_MAX], music_dir[PATH_MAX], song[PATH_MAX];
        snprintf(seq_mk, sizeof(seq_mk), "%s/seq.marker", g_tmp);
        snprintf(manual_sh, sizeof(manual_sh), "%s/fake_manual", g_tmp);
        snprintf(shuffle_sh, sizeof(shuffle_sh), "%s/fake_shuffle", g_tmp);
        snprintf(fceux_slow, sizeof(fceux_slow), "%s/fake_fceux_slow", g_tmp);
        snprintf(music_dir, sizeof(music_dir), "%s/music", g_tmp);
        mkdir(music_dir, 0755);
        snprintf(song, sizeof(song), "%s/song.mp3", music_dir);
        write_file(song, "fake mp3");
        char src[2048];
        snprintf(src, sizeof(src),
            "#!/bin/sh\n"
            "trap 'echo manual-term >> \"%s\"; exit 0' TERM\n"
            "echo manual-ready >> \"%s\"\n"
            "while true; do sleep 0.1; done\n", seq_mk, seq_mk);
        write_file(manual_sh, src);
        snprintf(src, sizeof(src),
            "#!/bin/sh\n"
            "echo \"shuffle-start args: $@\" >> \"%s\"\n"
            "trap 'echo shuffle-term >> \"%s\"; exit 0' TERM\n"
            "while true; do sleep 0.1; done\n", seq_mk, seq_mk);
        write_file(shuffle_sh, src);
        snprintf(src, sizeof(src),
            "#!/bin/sh\n"
            "sleep 1\n"
            "exit 0\n");
        write_file(fceux_slow, src);
        chmod(manual_sh, 0755);
        chmod(shuffle_sh, 0755);
        chmod(fceux_slow, 0755);
        setenv("NES_TEST_FCEUX_PATH", fceux_slow, 1);
        setenv("NES_TEST_NESPAD_PATH", "/tmp/nes_launch_no_such_nespad", 1);
        setenv("NES_TEST_PAD_WAIT_MS", "0", 1);
        setenv("NES_TEST_MUSIC_DIR", music_dir, 1);
        setenv("NES_TEST_MUSIC_EXE", shuffle_sh, 1);

        /* 8. game_audio = game sound: manual playback stopped,
         * no shuffle started, not resumed after the game. */
        unlink(seq_mk);
        g_audio_cfg.game_audio = 0;
        pid_t manual = fork();
        if (manual == 0) { execl(manual_sh, manual_sh, (char *)NULL); _exit(127); }
        mp3_test_adopt_child(manual);
        /* let the trap install before launch kills it */
        for (int i = 0; i < 50 && !file_has(seq_mk, "manual-ready"); i++)
            usleep(20 * 1000);
        launch_nes(rom);
        errno = 0;
        CHECK(kill(manual, 0) != 0 && errno == ESRCH,
              "v2.21 game sound: manual player stopped + reaped on game entry");
        CHECK(file_has(seq_mk, "manual-term"),
              "v2.21 game sound: manual player got SIGTERM");
        CHECK(!file_has(seq_mk, "shuffle-start"),
              "v2.21 game sound: no shuffle player started");
        CHECK(mp3_test_playing() == 0,
              "v2.21 game sound: manual playback not resumed after game");

        /* 9. game_audio = music: manual stopped BEFORE the
         * shuffle child starts (never two players), shuffle
         * runs during the game and is stopped on exit. */
        unlink(seq_mk);
        g_audio_cfg.game_audio = 1;
        manual = fork();
        if (manual == 0) { execl(manual_sh, manual_sh, (char *)NULL); _exit(127); }
        mp3_test_adopt_child(manual);
        for (int i = 0; i < 50 && !file_has(seq_mk, "manual-ready"); i++)
            usleep(20 * 1000);
        launch_nes(rom);
        errno = 0;
        CHECK(kill(manual, 0) != 0 && errno == ESRCH,
              "v2.21 music: manual player stopped + reaped on game entry");
        CHECK(file_has(seq_mk, "shuffle-start args: --play-mp3-shuffle"),
              "v2.21 music: shuffle player started");
        {
            /* order in the sequence marker */
            char buf[4096] = "";
            FILE *f = fopen(seq_mk, "r");
            if (f) {
                size_t nn = fread(buf, 1, sizeof(buf) - 1, f);
                buf[nn] = 0;
                fclose(f);
            }
            const char *mt = strstr(buf, "manual-term");
            const char *ss = strstr(buf, "shuffle-start");
            CHECK(mt && ss && mt < ss,
                  "v2.21 music: manual stopped before shuffle started (no overlap)");
            CHECK(strstr(buf, "shuffle-term") != NULL,
                  "v2.21 music: shuffle stopped on game exit");
        }
        CHECK(mp3_test_playing() == 0,
              "v2.21 music: manual playback not resumed after game");
        g_audio_cfg.game_audio = 0;
    }

    /* cleanup (best effort; the temp dir is under /tmp) */
    {
        char cmd[PATH_MAX + 32];
        snprintf(cmd, sizeof(cmd), "rm -rf %s", g_tmp);
        int rc = system(cmd);
        (void)rc;
    }
    printf(failures ? "NES_LAUNCH TEST: %d FAILURES\n" : "NES_LAUNCH TEST: all checks passed\n", failures);
    return failures ? 1 : 0;
}
