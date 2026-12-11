/* Host test for v2.17 -- audio config parse/save/clamp (src/audio_config.c).
 *
 * Pure logic, no LVGL/ALSA: exercises the _path variants against temp
 * files (the default-path wrappers just pass AUDIO_CONFIG_PATH).
 * Checks:
 *   (a) missing file -> defaults (vol 63, muted 0, dac_on 1);
 *   (b) headphone_vol clamped to 0..63 (both directions);
 *   (c) muted/dac_on accept only 0/1, anything else -> default;
 *   (d) unknown keys + malformed lines ignored, valid lines still read;
 *   (e) save -> load round-trip preserves all three fields;
 *   (f) save writes the exact shared-contract format (headphone_vol= /
 *       muted= / dac_on= lines, the format FCEUX r10 reads);
 *   (g) audio_config_defaults() returns the contract defaults.
 * v2.19 adds game_audio (0=game sound, 1=shuffle music):
 *   (h) default/missing/invalid -> 0; 1 reads as 1; round-trip;
 *       saved file carries the game_audio= line (FCEUX ignores it).
 * Build: same line as the other host tests (test/test_audio_config.c
 * + all src/*.c except main + lvgl + evdev stub), run from the tree
 * root. Exit 0 = all checks pass.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "audio_config.h"

static int failures = 0;
#define CHECK(cond, msg) do { \
    if (cond) printf("PASS: %s\n", msg); \
    else { printf("FAIL: %s\n", msg); failures++; } \
} while (0)

static void write_file(const char *path, const char *content)
{
    FILE *f = fopen(path, "w");
    if (!f) { printf("FAIL: cannot write %s\n", path); failures++; return; }
    fputs(content, f);
    fclose(f);
}

static int file_contains(const char *path, const char *needle)
{
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char buf[512];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = 0;
    return strstr(buf, needle) != NULL;
}

int main(void)
{
    const char *p = "/tmp/test_audio_config.conf";
    audio_config_t cfg;

    /* (g) defaults */
    audio_config_defaults(&cfg);
    CHECK(cfg.headphone_vol == 63 && cfg.muted == 0 && cfg.dac_on == 1,
          "defaults are vol 63, muted 0, dac_on 1");
    CHECK(cfg.game_audio == 0, "default game_audio is 0 (game sound)");

    /* (a) missing file -> defaults, return -1 */
    unlink(p);
    int rc = audio_config_load_path(p, &cfg);
    CHECK(rc == -1, "missing file returns -1");
    CHECK(cfg.headphone_vol == 63 && cfg.muted == 0 && cfg.dac_on == 1,
          "missing file falls back to defaults");
    CHECK(cfg.game_audio == 0, "missing file: game_audio falls back to 0");

    /* (b) clamp, both directions */
    write_file(p, "headphone_vol=99\nmuted=0\ndac_on=1\n");
    audio_config_load_path(p, &cfg);
    CHECK(cfg.headphone_vol == 63, "headphone_vol=99 clamps to 63");
    write_file(p, "headphone_vol=-5\nmuted=0\ndac_on=1\n");
    audio_config_load_path(p, &cfg);
    CHECK(cfg.headphone_vol == 0, "headphone_vol=-5 clamps to 0");
    write_file(p, "headphone_vol=30\nmuted=0\ndac_on=1\n");
    audio_config_load_path(p, &cfg);
    CHECK(cfg.headphone_vol == 30, "headphone_vol=30 reads as 30");

    /* (c) muted/dac_on only 0/1 */
    write_file(p, "headphone_vol=63\nmuted=2\ndac_on=7\n");
    audio_config_load_path(p, &cfg);
    CHECK(cfg.muted == 0 && cfg.dac_on == 1,
          "muted=2 / dac_on=7 fall back to defaults (0/1)");
    write_file(p, "headphone_vol=63\nmuted=1\ndac_on=0\n");
    audio_config_load_path(p, &cfg);
    CHECK(cfg.muted == 1 && cfg.dac_on == 0,
          "muted=1 / dac_on=0 read as 1/0");

    /* (d) unknown keys + malformed lines ignored */
    write_file(p, "headphone_vol=42\nfoo=bar\nmuted=1\nthis is not a line\ndac_on=0\n");
    audio_config_load_path(p, &cfg);
    CHECK(cfg.headphone_vol == 42 && cfg.muted == 1 && cfg.dac_on == 0,
          "unknown keys and malformed lines ignored, valid lines still read");

    /* (e) save -> load round-trip */
    cfg.headphone_vol = 17; cfg.muted = 1; cfg.dac_on = 0;
    rc = audio_config_save_path(p, &cfg);
    CHECK(rc == 0, "save returns 0");
    audio_config_t cfg2;
    audio_config_load_path(p, &cfg2);
    CHECK(cfg2.headphone_vol == 17 && cfg2.muted == 1 && cfg2.dac_on == 0,
          "save -> load round-trip preserves all three fields");

    /* (f) exact shared-contract format (FCEUX r10 reads these lines) */
    CHECK(file_contains(p, "headphone_vol=17\n"), "saved file has headphone_vol=17 line");
    CHECK(file_contains(p, "muted=1\n"), "saved file has muted=1 line");
    CHECK(file_contains(p, "dac_on=0\n"), "saved file has dac_on=0 line");

    /* save clamps too (a caller passing 99 must not persist 99) */
    cfg.headphone_vol = 99; cfg.muted = 0; cfg.dac_on = 1;
    audio_config_save_path(p, &cfg);
    audio_config_load_path(p, &cfg2);
    CHECK(cfg2.headphone_vol == 63, "save clamps headphone_vol=99 to 63");

    /* (h) v2.19 game_audio: parse 0/1, invalid/missing -> 0 */
    write_file(p, "headphone_vol=63\nmuted=0\ndac_on=1\ngame_audio=1\n");
    audio_config_load_path(p, &cfg);
    CHECK(cfg.game_audio == 1, "game_audio=1 reads as 1 (music)");
    write_file(p, "headphone_vol=63\nmuted=0\ndac_on=1\ngame_audio=0\n");
    audio_config_load_path(p, &cfg);
    CHECK(cfg.game_audio == 0, "game_audio=0 reads as 0 (game sound)");
    write_file(p, "headphone_vol=63\nmuted=0\ndac_on=1\ngame_audio=2\n");
    audio_config_load_path(p, &cfg);
    CHECK(cfg.game_audio == 0, "game_audio=2 (invalid) falls back to 0");
    write_file(p, "headphone_vol=63\nmuted=0\ndac_on=1\ngame_audio=-1\n");
    audio_config_load_path(p, &cfg);
    CHECK(cfg.game_audio == 0, "game_audio=-1 (invalid) falls back to 0");
    write_file(p, "headphone_vol=63\nmuted=0\ndac_on=1\n");
    audio_config_load_path(p, &cfg);
    CHECK(cfg.game_audio == 0,
          "old-format file without game_audio -> 0 (backward compatible)");
    /* round-trip + saved line present */
    cfg.headphone_vol = 40; cfg.muted = 0; cfg.dac_on = 1; cfg.game_audio = 1;
    rc = audio_config_save_path(p, &cfg);
    CHECK(rc == 0, "save with game_audio=1 returns 0");
    audio_config_load_path(p, &cfg2);
    CHECK(cfg2.game_audio == 1 && cfg2.headphone_vol == 40,
          "save -> load round-trip preserves game_audio=1");
    CHECK(file_contains(p, "game_audio=1\n"),
          "saved file has game_audio=1 line");
    CHECK(file_contains(p, "headphone_vol=40\n") &&
          file_contains(p, "muted=0\n") &&
          file_contains(p, "dac_on=1\n"),
          "original three contract lines unchanged alongside game_audio");

    unlink(p);
    if (failures) printf("%d FAILURES\n", failures);
    else printf("ALL AUDIO CONFIG TESTS PASSED\n");
    return failures ? 1 : 0;
}
