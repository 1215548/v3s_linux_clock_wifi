/* test_jpg.c -- host test harness for jpg_to_truecolor() (v1.8).
 * Build: gcc -O2 -Wall -I. -Isrc -Ilvgl -Ilv_drivers test/test_jpg.c \
 *          src/wallpaper.c src/tjpgd/tjpgd.c -lpthread -lm -o /tmp/test_jpg
 * Usage: /tmp/test_jpg <in.jpg> <out.truecolor>
 * Checks: return value, output size == 1536000, every pixel alpha == 0xff
 * (uncovered pixels would stay 0x00 from the memset), plus sample pixels.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include "wallpaper.h"

/* stubs for the symbols wallpaper.c references (real ones live in common.c / wifi.c) */
pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
char g_dl_status[256];
char g_cur_wallpaper[256];
char g_pending_wallpaper[256];
int g_worker_busy = 0, g_ap_on = 0, g_wifi_ok = 0, g_wifi_done = 0;
void log_add(const char *line) { (void)line; }
int run_cmd(const char *cmd) { (void)cmd; return 0; }
int file_exists(const char *p) { FILE *f = fopen(p, "rb"); if (f) { fclose(f); return 1; } return 0; }
int wifi_connect_saved_inner(void) { return 0; }

int main(int argc, char **argv)
{
    if (argc != 3) { fprintf(stderr, "usage: %s <in.jpg> <out.truecolor>\n", argv[0]); return 2; }
    int ok = jpg_to_truecolor(argv[1], argv[2]);
    printf("jpg_to_truecolor(%s) = %d\n", argv[1], ok);
    if (!ok) return 1;
    FILE *f = fopen(argv[2], "rb");
    if (!f) { printf("FAIL: cannot open output\n"); return 1; }
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    printf("output size = %ld (expect %d)\n", sz, WALLPAPER_SIZE);
    if (sz != WALLPAPER_SIZE) { fclose(f); return 1; }
    uint8_t *px = malloc(WALLPAPER_SIZE);
    if (fread(px, 1, WALLPAPER_SIZE, f) != WALLPAPER_SIZE) { printf("FAIL: short read\n"); return 1; }
    fclose(f);
    long alpha_bad = 0, pure_black = 0;
    for (long i = 0; i < (long)HOR_RES * VER_RES; i++) {
        uint8_t *p = px + i * 4;
        if (p[3] != 0xff) alpha_bad++;
        if (p[0] == 0 && p[1] == 0 && p[2] == 0) pure_black++;
    }
    printf("pixels with alpha != 0xff (unwritten): %ld / %d\n", alpha_bad, HOR_RES * VER_RES);
    printf("pure-black pixels: %ld\n", pure_black);
    /* sample pixels: corners + center (B,G,R,A) */
    int pts[5][2] = {{0,0},{799,0},{0,479},{799,479},{400,240}};
    for (int i = 0; i < 5; i++) {
        uint8_t *p = px + ((size_t)pts[i][1] * HOR_RES + pts[i][0]) * 4;
        printf("  (%d,%d): B=%3d G=%3d R=%3d A=%3d\n", pts[i][0], pts[i][1], p[0], p[1], p[2], p[3]);
    }
    free(px);
    if (alpha_bad != 0) { printf("FAIL: buffer not fully written\n"); return 1; }
    printf("PASS\n");
    return 0;
}
