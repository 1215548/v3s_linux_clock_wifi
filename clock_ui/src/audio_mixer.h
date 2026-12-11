/* audio_mixer.h -- v2.17: apply g_audio_cfg to the V3s codec mixer.
 * v2.18: + audio_alsa_env_setup() (shared ALSA config path setup,
 * used by the arecord/aplay/MP3 children too) and
 * audio_mixer_prepare_rec() (Mic1 capture path for recording).
 * Same control sequence as FCEUX r7 v3s_audio_setup.cpp (find the
 * simple-mixer element by name, never by index). Returns 0 on success,
 * -1 on any failure; never crashes, never blocks startup -- a failure
 * only logs "[audio] warning: ..." to stderr and leaves the UI usable.
 */
#ifndef AUDIO_MIXER_H
#define AUDIO_MIXER_H

#include "audio_config.h"

/* Apply cfg to the hw:0 mixer: 'Headphone Source' enum -> "DAC",
 * 'Headphone' volume = cfg->headphone_vol, 'Headphone' switch on iff
 * !muted, 'DAC' switch on iff dac_on. */
int audio_mixer_apply(const audio_config_t *cfg);

/* v2.18: point alsa-lib at the board config (/usr/share/alsa/) --
 * only when the file exists, and never overriding env values already
 * set. Safe to call repeatedly; also used by the arecord/aplay/MP3
 * player children before they touch ALSA. */
void audio_alsa_env_setup(void);

/* v2.18: prepare the mixer for microphone recording (board-proven
 * 2026-12-10: with these switches open, arecord records audible
 * sound and aplay plays it back; without them the record path stays
 * silent/EIO). Steps: audio_mixer_apply(cfg) first (Headphone Source
 * DAC, Headphone volume/switch per cfg, DAC switch), then 'Mic1'
 * capture switch on, 'Mic1 Boost' volume 4, 'ADC Gain' volume 4.
 * Returns 0 on success, -1 on any failure (caller refuses to start
 * recording and shows 混音器：不可用). Never crashes. */
int audio_mixer_prepare_rec(const audio_config_t *cfg);

#endif /* AUDIO_MIXER_H */
