/* Host test for v2.0.3 screenshot cap (screenshot.c) -- the screenshot
 * directory used to grow without bound (one BMP + one PPM per tap,
 * ~2.3 MB each, no cap, no rotation), and the user reported the UI
 * feeling better after deleting all saved screenshots (board 2026-12-01
 * 00:24). screenshot_prune_old() keeps only the newest SCREENSHOT_KEEP
 * (20) pairs and deletes older ones; screenshot_startup_log() logs the
 * file count + /data free space at startup.
 *
 * Run under a user namespace with a tmpfs /data (see run_asan.sh):
 * seed 25 pairs, run this binary, expect exactly the newest 20 pairs
 * (40 files) left and the 5 oldest pairs gone.
 * Build: gcc -O1 -g -I. -Isrc test/test_shot_cap.c src/common.c
 *        src/screenshot.c [all lvgl .c] lv_font_gb2312_16.c
 *        lv_font_gb2312_28.c -lpthread -lm
 * Exit 0 = all checks pass. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include "common.h"
#include "screenshot.h"

static int failures = 0;
#define CHECK(cond, msg) do { \
    if (cond) printf("PASS: %s\n", msg); \
    else { printf("FAIL: %s\n", msg); failures++; } \
} while (0)

int main(void)
{
    screenshot_startup_log();   /* prints "screenshots: N files, /data free ... MB" */
    screenshot_prune_old();

    DIR *d = opendir(SCREENSHOT_DIR);
    if (!d) { printf("FAIL: cannot open %s\n", SCREENSHOT_DIR); return 1; }
    int n = 0;
    int oldest_gone = 1;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        n++;
        /* the 5 oldest pairs (000000..000004) must be gone; the newest
         * 20 pairs (000005..000024) must remain */
        if (strncmp(de->d_name, "screenshot_20261201_000000", 26) == 0) oldest_gone = 0;
        if (strncmp(de->d_name, "screenshot_20261201_000001", 26) == 0) oldest_gone = 0;
        if (strncmp(de->d_name, "screenshot_20261201_000002", 26) == 0) oldest_gone = 0;
        if (strncmp(de->d_name, "screenshot_20261201_000003", 26) == 0) oldest_gone = 0;
        if (strncmp(de->d_name, "screenshot_20261201_000004", 26) == 0) oldest_gone = 0;
    }
    closedir(d);
    printf("  shot cap: %d files left (expect 40 = newest 20 pairs)\n", n);
    CHECK(n == 40, "shot cap: exactly the newest 20 pairs (40 files) remain");
    CHECK(oldest_gone, "shot cap: the 5 oldest pairs are deleted");
    printf(failures ? "SHOT_CAP TEST: %d FAILURES\n" : "SHOT_CAP TEST: all checks passed\n", failures);
    return failures ? 1 : 0;
}
