/* audio_rec.h -- v2.18: microphone recorder, pure logic (no LVGL,
 * no ALSA, no fork). Host-testable: WAV duration math, recording
 * directory scan, max-10 pruning, new-file naming.
 *
 * Board facts (verified 2026-12-10): arecord records 48kHz stereo
 * S16_LE, i.e. 192000 bytes per second of audio. Files live in
 * /usr/create_by_E/recoder/ (note the spelling: recoder, not
 * recorder), named rec_YYYYMMDD_HHMMSS.wav. At most 10 files are
 * kept; saving an 11th deletes the oldest first.
 */
#ifndef AUDIO_REC_H
#define AUDIO_REC_H

#include <stddef.h>

/* User-chosen directory (board path, one place to change). */
#define REC_DIR "/usr/create_by_E/recoder/"
#define REC_DIR_NO_SLASH "/usr/create_by_E/recoder"
/* Max recordings kept on disk. */
#define REC_MAX_FILES 10
/* arecord format: 48000 Hz, stereo, S16_LE. */
#define REC_SAMPLE_RATE 48000
#define REC_CHANNELS 2
#define REC_BYTES_PER_SEC (REC_SAMPLE_RATE * REC_CHANNELS * 2) /* 192000 */

/* One entry in the recording list. name is the bare file name
 * (rec_YYYYMMDD_HHMMSS.wav); path is the full path. duration_sec
 * comes from the file size (see audio_wav_duration_sec). */
typedef struct {
    char name[128];
    char path[512];
    long duration_sec;
} rec_item_t;

#define REC_LIST_MAX 64
typedef struct {
    rec_item_t items[REC_LIST_MAX];
    int n;
} rec_list_t;

/* WAV duration from file size: (size - 44) / 192000 seconds, where
 * 44 is the WAV header. size <= 44 (empty / header-only file) -> 0. */
long audio_wav_duration_sec(long file_size);

/* Format seconds as "mm:ss" (hours fold into minutes: 65:07 for
 * 3907 s). Always NUL-terminates. */
void audio_fmt_mmss(char *out, size_t n, long seconds);

/* ".wav" suffix, case-insensitive (".WAV" counts). ".wav.bak" does
 * not count. */
int audio_rec_name_is_wav(const char *name);

/* Scan dir for *.wav regular files (no symlink following, no
 * recursion). Items are sorted by name ascending -- rec_ timestamps
 * sort chronologically, so items[0] is the oldest. Fills duration
 * from each file's size. Returns the count (0 if the dir is missing
 * or empty), or -1 if the dir cannot be opened at all. */
int audio_rec_scan(const char *dir, rec_list_t *list);

/* Delete the oldest files in dir until at most `keep` remain.
 * Returns the number of files deleted, or -1 if the dir cannot be
 * scanned. A file that cannot be deleted is skipped (counted as
 * kept) rather than aborting the whole prune. */
int audio_rec_prune(const char *dir, int keep);

/* Build the path for a new recording in dir (mkdir -p dir first;
 * returns -1 if the directory cannot be created). The name is
 * rec_YYYYMMDD_HHMMSS.wav from the local time (the app sets
 * TZ=CST-8 at startup). If that name already exists (two recordings
 * started in the same second), append _2, _3, ... until free. */
int audio_rec_new_path(const char *dir, char *out, size_t n);

#endif /* AUDIO_REC_H */
