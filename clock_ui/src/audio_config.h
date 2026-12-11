/* audio_config.h -- v2.17: /data/audio.conf, shared with FCEUX r10.
 *
 * Plain text, key=value lines:
 *   headphone_vol=N (0-63), muted=0/1, dac_on=0/1.
 * Missing/invalid file falls back to vol 63, muted 0, dac_on 1.
 * This format is a shared contract with the FCEUX r10 agent -- do NOT
 * change it without coordinating. Pure logic (no LVGL, no ALSA), so
 * the host test (test/test_audio_config.c) exercises it directly.
 *
 * v2.19 adds one key: game_audio=0/1 (0 = game sound, 1 = shuffle
 * music from the MP3 dir while a game runs; the game then starts
 * with SDL_AUDIODRIVER=dummy so it does not grab the exclusive ALSA
 * device). FCEUX r10 ignores unknown keys, so the new key is
 * backward compatible; the three original keys are byte-identical
 * in format and meaning. Missing/invalid game_audio -> 0.
 */
#ifndef AUDIO_CONFIG_H
#define AUDIO_CONFIG_H

#define AUDIO_CONFIG_PATH "/data/audio.conf"
#define AUDIO_VOL_DEFAULT 63
#define AUDIO_VOL_MIN 0
#define AUDIO_VOL_MAX 63

typedef struct {
    int headphone_vol;   /* 0..63 */
    int muted;           /* 0/1 */
    int dac_on;          /* 0/1 */
    int game_audio;      /* v2.19: 0 = game sound, 1 = shuffle music */
} audio_config_t;

extern audio_config_t g_audio_cfg;
/* 1 = last audio_mixer_apply() succeeded, 0 = mixer unavailable.
 * Set by main() at startup and by ui_audio.c on every change; the
 * audio screen shows it as a status line. */
extern int g_audio_mixer_ok;

void audio_config_defaults(audio_config_t *cfg);
/* Load from `path` (missing/unreadable -> defaults; out-of-range or
 * non-0/1 values -> that field's default; unknown/malformed lines
 * ignored). Returns 0 on success, -1 when the file could not be read
 * (cfg still holds defaults). */
int audio_config_load_path(const char *path, audio_config_t *cfg);
/* Save to `path` atomically (tmp + rename, same pattern as
 * ui_config_save). Returns 0 on success, -1 on failure. */
int audio_config_save_path(const char *path, const audio_config_t *cfg);
/* Default-path wrappers over AUDIO_CONFIG_PATH. */
int audio_config_load(void);
int audio_config_save(void);

#endif /* AUDIO_CONFIG_H */
