/* audio_mp3.h -- v2.18: MP3 player.
 *
 * Two parts, deliberately split so the host test can drive the pure
 * part without audio hardware:
 *
 * (a) Duration scan (pure logic): walks MP3 frame HEADERS only --
 * no Huffman/IMDCT decode -- so listing a directory is fast even on
 * the single-core V3s. Sums 1152 samples per MPEG-1 Layer III frame
 * (576 for MPEG-2/2.5) divided by the sample rate. Skips an ID3v2
 * tag at the file start; stops at the first undecodable stretch
 * (trailing ID3v1/APE tags just truncate the estimate).
 *
 * (b) Playback (ALSA, board only): audio_mp3_play_file() decodes
 * with minimp3 (single-header public-domain decoder, vendored at
 * src/vendor/minimp3.h -- userspace code compiled into the app
 * binary, NOT a kernel module) and writes PCM to the ALSA "default"
 * device (plug: rate conversion, so any MP3 rate works -- the codec
 * itself runs at 48000). It runs as a hidden child mode of the same
 * binary (`v3s_clock_ui --play-mp3 <file>`), fork/exec'd by the UI
 * exactly like the arecord/aplay children; SIGTERM/SIGINT stops it
 * cleanly. Returns a process exit code: 0 = played to the end or
 * stopped, 1 = error.
 *
 * aplay CANNOT play MP3 (it only understands uncompressed WAV etc.),
 * which is why this decode step exists at all.
 */
#ifndef AUDIO_MP3_H
#define AUDIO_MP3_H

#include <stddef.h>

/* MP3 scan directory (board path, one place to change). */
#define MP3_DIR "/usr/create_by_E/music/"
#define MP3_DIR_NO_SLASH "/usr/create_by_E/music"

typedef struct {
    long samples;    /* total decoded-equivalent samples (all channels share the rate) */
    int rate;        /* sample rate in Hz (0 = unknown) */
    int channels;    /* 1 = mono, 2 = stereo (0 = unknown) */
} mp3_info_t;

/* ".mp3" suffix, case-insensitive (".MP3" counts). ".mp3.bak" does
 * not count. */
int audio_mp3_name_is_mp3(const char *name);

/* Scan one MP3 file's frame headers (full walk, exact sample
 * count) and fill info. Returns 0 on success (at least one
 * valid frame found), -1 if the file cannot be opened or no
 * valid frame is found. v2.21: the list screen no longer uses
 * this (whole-file walk = slow list entry on the board); kept
 * as the exact reference for the host test. */
int audio_mp3_scan_file(const char *path, mp3_info_t *info);

/* v2.21: fast duration probe (list screen + progress bar).
 * Reads only the file head: Xing/Info/VBRI total-frame count
 * when present (exact), else first-frame bitrate x audio byte
 * count estimate (exact for CBR, approximate for VBR without
 * Xing). Same info shape / return convention as scan_file. */
int audio_mp3_probe_file(const char *path, mp3_info_t *info);

/* Duration in whole seconds from a scan result (samples / rate). */
long audio_mp3_duration_sec(const mp3_info_t *info);

/* One entry in the MP3 list (same shape as rec_item_t so the shared
 * track-list UI can render both). */
typedef struct {
    char name[128];
    char path[512];
    long duration_sec;
} mp3_item_t;

#define MP3_LIST_MAX 128
typedef struct {
    mp3_item_t items[MP3_LIST_MAX];
    int n;
} mp3_list_t;

/* Scan dir for music regular files (.mp3/.m4a/.aac, no symlink
 * following, no recursion), name-sorted. Duration is computed
 * per file by header sniff, head-only in all cases (v2.21):
 * MP3 Xing/VBRI or bitrate estimate, M4A mdhd probe, ADTS
 * head-sampled estimate (a file whose headers cannot be read
 * gets duration 0 but is still listed -- it may still play).
 * Returns the count, or -1 if the dir cannot be opened at all. */
int audio_mp3_scan_dir(const char *dir, mp3_list_t *list);

/* (b) Player child mode: decode path to PCM and play it. Blocks
 * until the file ends, SIGTERM/SIGINT arrives, or an error occurs.
 * Logs progress to stderr. Never touches LVGL/fbdev (it runs before
 * the UI starts). Returns 0 on clean end/stop, 1 on error.
 * v2.20: format is sniffed by header (ftyp -> M4A/AAC via FAAD2,
 * ADTS sync -> raw AAC via FAAD2, else MP3 via minimp3), so an
 * M4A renamed .mp3 plays too. */
int audio_mp3_play_file(const char *path);

/* v2.20: same, starting start_sec into the file (progress-bar
 * seek). MP3 seeks by frame-header scan, M4A by frame table,
 * ADTS by frame-header walk. start_sec <= 0 = from the start;
 * past the end plays nothing and returns 0. */
int audio_mp3_play_file_at(const char *path, long start_sec);

/* v2.20: music-file suffix for the list/shuffle/count scans:
 * .mp3 / .m4a / .aac, case-insensitive, true suffix only.
 * (Playback format is sniffed by header; the suffix only decides
 * what gets listed.) */
int audio_mp3_name_is_music(const char *name);

/* v2.20: clamp a seek target into [0, total]; total <= 0 (unknown
 * duration) clamps only the low end. Pure logic for the slider. */
long audio_mp3_clamp_seek(long target_sec, long total_sec);

/* v2.19: Fisher-Yates shuffle of 0..n-1 into order[] (pure logic,
 * host-testable). rand_fn(ctx) supplies randomness (any unsigned;
 * reduced modulo the remaining count). If avoid_first >= 0 and
 * n > 1, order[0] is guaranteed != avoid_first (used across shuffle
 * rounds so the last song of one round is not the first of the
 * next). n <= 0 is a no-op. */
void audio_mp3_shuffle_order(int *order, int n, int avoid_first,
                             unsigned (*rand_fn)(void *ctx), void *ctx);

/* v2.19: light directory count -- number of music regular files in
 * dir (same filters as audio_mp3_scan_dir but NO duration scan, so
 * it is fast enough for the game-launch path). Returns the count,
 * or -1 if the dir cannot be opened. */
int audio_mp3_count_dir(const char *dir);

/* v2.19: shuffle player child mode (`--play-mp3-shuffle <dir>`):
 * scan dir once, then loop forever playing the songs in shuffled
 * order (re-shuffled each round; with >1 song the last song of a
 * round never opens the next). A song that decodes to 0 samples
 * (e.g. an M4A renamed .mp3) is skipped; if a whole round plays
 * nothing, exits 1 instead of busy-looping. Missing dir / no music
 * exits 1 immediately. SIGTERM/SIGINT stops cleanly (exit 0).
 * v2.20: AAC files (M4A/ADTS, incl. renamed .mp3) play too. */
int audio_mp3_play_shuffle_dir(const char *dir);

#endif /* AUDIO_MP3_H */
