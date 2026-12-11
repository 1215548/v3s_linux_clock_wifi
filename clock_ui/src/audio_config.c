/* audio_config.c -- v2.17: /data/audio.conf load/save (see audio_config.h).
 * Pure logic, no LVGL/ALSA. Save is atomic (tmp + rename) like
 * ui_config_save, so a reader never sees a half-written file. */
#include "audio_config.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

audio_config_t g_audio_cfg = { AUDIO_VOL_DEFAULT, 0, 1, 0 };
int g_audio_mixer_ok = 0;

void audio_config_defaults(audio_config_t *cfg)
{
    if (!cfg) return;
    cfg->headphone_vol = AUDIO_VOL_DEFAULT;
    cfg->muted = 0;
    cfg->dac_on = 1;
    cfg->game_audio = 0;
}

static int clamp_vol(int v)
{
    if (v < AUDIO_VOL_MIN) return AUDIO_VOL_MIN;
    if (v > AUDIO_VOL_MAX) return AUDIO_VOL_MAX;
    return v;
}

int audio_config_load_path(const char *path, audio_config_t *cfg)
{
    if (!cfg) return -1;
    audio_config_defaults(cfg);
    if (!path) return -1;
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        int v;
        /* sscanf with a trailing anchor is overkill here: a line like
         * "headphone_vol=63x" parses as 63 and is clamped/kept -- the
         * value is still in range and the file is ours. Malformed
         * lines simply fail the sscanf and are ignored. */
        if (sscanf(line, "headphone_vol=%d", &v) == 1)
            cfg->headphone_vol = clamp_vol(v);
        else if (sscanf(line, "muted=%d", &v) == 1 && (v == 0 || v == 1))
            cfg->muted = v;
        else if (sscanf(line, "dac_on=%d", &v) == 1 && (v == 0 || v == 1))
            cfg->dac_on = v;
        else if (sscanf(line, "game_audio=%d", &v) == 1 && (v == 0 || v == 1))
            cfg->game_audio = v;
    }
    fclose(f);
    return 0;
}

int audio_config_save_path(const char *path, const audio_config_t *cfg)
{
    if (!path || !cfg) return -1;
    char tmp[300];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "w");
    if (!f) return -1;
    fprintf(f, "headphone_vol=%d\nmuted=%d\ndac_on=%d\ngame_audio=%d\n",
            clamp_vol(cfg->headphone_vol),
            cfg->muted ? 1 : 0,
            cfg->dac_on ? 1 : 0,
            cfg->game_audio ? 1 : 0);
    if (fclose(f) != 0) { unlink(tmp); return -1; }
    if (rename(tmp, path) != 0) { unlink(tmp); return -1; }
    return 0;
}

int audio_config_load(void)
{
    return audio_config_load_path(AUDIO_CONFIG_PATH, &g_audio_cfg);
}

int audio_config_save(void)
{
    return audio_config_save_path(AUDIO_CONFIG_PATH, &g_audio_cfg);
}
