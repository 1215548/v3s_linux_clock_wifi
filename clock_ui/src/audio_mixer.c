/* audio_mixer.c -- v2.17: apply the audio config to the V3s codec
 * mixer via the ALSA simple-mixer API (static alsa-lib, same calls as
 * FCEUX r7 v3s_audio_setup.cpp).
 *
 * Board facts (verified 2026-12-10): after a reboot the codec mixer
 * defaults are Headphone volume 0 [off], DAC switch [off], Headphone
 * Source already DAC. The static libasound was built with a config
 * path baked in (/home/hatch/...) that does not exist on the board, so
 * ALSA_CONFIG_PATH/DIR must point at /usr/share/alsa/ first -- only
 * when the file exists, and never overriding env values already set.
 * Any failure here only warns (stderr) and returns -1; the caller
 * (main at startup, ui_audio on change) keeps the UI usable and shows
 * the mixer status on the audio screen.
 * v2.18: + audio_alsa_env_setup() (the setenv block, extracted so the
 * arecord/aplay/MP3 children can call it too) and
 * audio_mixer_prepare_rec() (Mic1 capture path for the recorder). */
#include "audio_mixer.h"

#include <alsa/asoundlib.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* v2.18: ALSA config location (only if not already set, and only if
 * the board-side config actually exists). Extracted from
 * audio_mixer_apply() unchanged; the record/play children call it
 * before they touch ALSA (they inherit the UI process env, but an
 * explicit call here is harmless and covers the --play-mp3 child,
 * which never went through the UI startup path). */
void audio_alsa_env_setup(void)
{
    if (!getenv("ALSA_CONFIG_PATH") &&
        access("/usr/share/alsa/alsa.conf", F_OK) == 0)
        setenv("ALSA_CONFIG_PATH", "/usr/share/alsa/alsa.conf", 0);
    if (!getenv("ALSA_CONFIG_DIR") &&
        access("/usr/share/alsa/alsa.conf", F_OK) == 0)
        setenv("ALSA_CONFIG_DIR", "/usr/share/alsa", 0);
}

static snd_mixer_elem_t *audio_find_selem(snd_mixer_t *mixer, const char *name)
{
    snd_mixer_selem_id_t *sid;
    snd_mixer_selem_id_alloca(&sid);
    snd_mixer_selem_id_set_index(sid, 0);
    snd_mixer_selem_id_set_name(sid, name);
    return snd_mixer_find_selem(mixer, sid);
}

/* Set a playback switch on (on=1) or off (on=0). Element must exist
 * and have a playback switch; failure warns and returns -1. */
static int audio_set_switch(snd_mixer_elem_t *elem, const char *name, int on)
{
    if (!elem) {
        fprintf(stderr, "[audio] warning: mixer control '%s' not found\n", name);
        return -1;
    }
    if (!snd_mixer_selem_has_playback_switch(elem)) {
        fprintf(stderr, "[audio] warning: '%s' has no playback switch\n", name);
        return -1;
    }
    if (snd_mixer_selem_set_playback_switch_all(elem, on ? 1 : 0) < 0) {
        fprintf(stderr, "[audio] warning: failed to set '%s' switch %s\n",
                name, on ? "on" : "off");
        return -1;
    }
    return 0;
}

/* Set the 'Headphone Source' enum item to "DAC" (found by name, not
 * index, so a different item order is harmless). */
static int audio_set_source_dac(snd_mixer_elem_t *elem)
{
    if (!elem) {
        fprintf(stderr, "[audio] warning: mixer control 'Headphone Source' not found\n");
        return -1;
    }
    if (!snd_mixer_selem_is_enumerated(elem)) {
        fprintf(stderr, "[audio] warning: 'Headphone Source' is not an enum\n");
        return -1;
    }
    int items = snd_mixer_selem_get_enum_items(elem);
    for (int i = 0; i < items; i++) {
        char buf[64];
        if (snd_mixer_selem_get_enum_item_name(elem, (unsigned int)i,
                                              sizeof(buf), buf) < 0)
            continue;
        if (strcmp(buf, "DAC") == 0) {
            /* Enum is joined on this codec; set both channels,
             * tolerating a failure on the second one. */
            if (snd_mixer_selem_set_enum_item(elem, SND_MIXER_SCHN_FRONT_LEFT,
                                             (unsigned int)i) < 0) {
                fprintf(stderr, "[audio] warning: failed to set 'Headphone Source' to DAC\n");
                return -1;
            }
            snd_mixer_selem_set_enum_item(elem, SND_MIXER_SCHN_FRONT_RIGHT,
                                         (unsigned int)i);
            return 0;
        }
    }
    fprintf(stderr, "[audio] warning: 'Headphone Source' has no 'DAC' item\n");
    return -1;
}

int audio_mixer_apply(const audio_config_t *cfg)
{
    if (!cfg) return -1;
    audio_alsa_env_setup();

    /* 2. Mixer setup on card hw:0. */
    snd_mixer_t *mixer = NULL;
    if (snd_mixer_open(&mixer, 0) < 0) {
        fprintf(stderr, "[audio] warning: snd_mixer_open failed\n");
        return -1;
    }
    int rc = -1;
    if (snd_mixer_attach(mixer, "hw:0") < 0) {
        fprintf(stderr, "[audio] warning: snd_mixer_attach hw:0 failed\n");
    } else if (snd_mixer_selem_register(mixer, NULL, NULL) < 0) {
        fprintf(stderr, "[audio] warning: snd_mixer_selem_register failed\n");
    } else if (snd_mixer_load(mixer) < 0) {
        fprintf(stderr, "[audio] warning: snd_mixer_load failed\n");
    } else {
        int ok = 1;
        if (audio_set_source_dac(audio_find_selem(mixer, "Headphone Source")) != 0)
            ok = 0;
        snd_mixer_elem_t *hp = audio_find_selem(mixer, "Headphone");
        if (!hp) {
            fprintf(stderr, "[audio] warning: mixer control 'Headphone' not found\n");
            ok = 0;
        } else if (!snd_mixer_selem_has_playback_volume(hp)) {
            fprintf(stderr, "[audio] warning: 'Headphone' has no playback volume\n");
            ok = 0;
        } else if (snd_mixer_selem_set_playback_volume_all(hp, (long)cfg->headphone_vol) < 0) {
            fprintf(stderr, "[audio] warning: failed to set 'Headphone' volume %d\n",
                    cfg->headphone_vol);
            ok = 0;
        } else if (audio_set_switch(hp, "Headphone", !cfg->muted) != 0) {
            ok = 0;
        }
        if (audio_set_switch(audio_find_selem(mixer, "DAC"), "DAC", cfg->dac_on) != 0)
            ok = 0;
        /* Read back what the hardware actually holds (r7 pattern). */
        long hp_vol = -1;
        int hp_sw = -1, dac_sw = -1;
        snd_mixer_elem_t *hp_rb = audio_find_selem(mixer, "Headphone");
        if (hp_rb) {
            snd_mixer_selem_get_playback_volume(hp_rb, SND_MIXER_SCHN_FRONT_LEFT, &hp_vol);
            snd_mixer_selem_get_playback_switch(hp_rb, SND_MIXER_SCHN_FRONT_LEFT, &hp_sw);
        }
        snd_mixer_elem_t *dac_rb = audio_find_selem(mixer, "DAC");
        if (dac_rb)
            snd_mixer_selem_get_playback_switch(dac_rb, SND_MIXER_SCHN_FRONT_LEFT, &dac_sw);
        fprintf(stderr, "[audio] readback: Headphone vol %ld switch %s, DAC switch %s\n",
                hp_vol, hp_sw == 1 ? "on" : (hp_sw == 0 ? "off" : "?"),
                dac_sw == 1 ? "on" : (dac_sw == 0 ? "off" : "?"));
        rc = ok ? 0 : -1;
    }
    snd_mixer_close(mixer);
    if (rc == 0)
        fprintf(stderr, "[audio] applied: vol %d muted %d dac_on %d, source DAC\n",
                cfg->headphone_vol, cfg->muted, cfg->dac_on);
    return rc;
}

/* v2.18: record-path helpers. The sun8i analog codec's Mic1/Boost/
 * ADC controls are simple-mixer elements; which side (capture vs
 * playback) each volume lives on is a driver detail, so set helpers
 * try the capture side first and fall back to playback. The
 * board-proven commands are `amixer set 'Mic1' cap on`,
 * `amixer set 'Mic1 Boost' 4`, `amixer set 'ADC Gain' 4`
 * (2026-12-10: with these open, arecord records audible sound). */
static int audio_set_cap_switch(snd_mixer_elem_t *elem, const char *name, int on)
{
    if (!elem) {
        fprintf(stderr, "[audio] warning: mixer control '%s' not found\n", name);
        return -1;
    }
    if (snd_mixer_selem_has_capture_switch(elem)) {
        if (snd_mixer_selem_set_capture_switch_all(elem, on ? 1 : 0) < 0) {
            fprintf(stderr, "[audio] warning: failed to set '%s' capture switch %s\n",
                    name, on ? "on" : "off");
            return -1;
        }
        return 0;
    }
    /* Fall back to the playback switch (same element, other side). */
    return audio_set_switch(elem, name, on);
}

static int audio_set_any_volume(snd_mixer_elem_t *elem, const char *name, long value)
{
    if (!elem) {
        fprintf(stderr, "[audio] warning: mixer control '%s' not found\n", name);
        return -1;
    }
    if (snd_mixer_selem_has_capture_volume(elem)) {
        if (snd_mixer_selem_set_capture_volume_all(elem, value) < 0) {
            fprintf(stderr, "[audio] warning: failed to set '%s' capture volume %ld\n",
                    name, value);
            return -1;
        }
        return 0;
    }
    if (snd_mixer_selem_has_playback_volume(elem)) {
        if (snd_mixer_selem_set_playback_volume_all(elem, value) < 0) {
            fprintf(stderr, "[audio] warning: failed to set '%s' volume %ld\n",
                    name, value);
            return -1;
        }
        return 0;
    }
    fprintf(stderr, "[audio] warning: '%s' has no volume\n", name);
    return -1;
}

int audio_mixer_prepare_rec(const audio_config_t *cfg)
{
    if (!cfg) return -1;
    /* Base playback path first (Headphone Source DAC, Headphone
     * volume/switch per saved config, DAC switch) -- the same call
     * the UI uses everywhere else, so recording never leaves the
     * playback path in a different state than the audio screen shows. */
    if (audio_mixer_apply(cfg) != 0) {
        fprintf(stderr, "[audio] warning: prepare_rec: base apply failed\n");
        return -1;
    }
    audio_alsa_env_setup();
    snd_mixer_t *mixer = NULL;
    if (snd_mixer_open(&mixer, 0) < 0) {
        fprintf(stderr, "[audio] warning: prepare_rec: snd_mixer_open failed\n");
        return -1;
    }
    int rc = -1;
    if (snd_mixer_attach(mixer, "hw:0") < 0) {
        fprintf(stderr, "[audio] warning: prepare_rec: snd_mixer_attach hw:0 failed\n");
    } else if (snd_mixer_selem_register(mixer, NULL, NULL) < 0) {
        fprintf(stderr, "[audio] warning: prepare_rec: selem_register failed\n");
    } else if (snd_mixer_load(mixer) < 0) {
        fprintf(stderr, "[audio] warning: prepare_rec: snd_mixer_load failed\n");
    } else {
        int ok = 1;
        if (audio_set_cap_switch(audio_find_selem(mixer, "Mic1"), "Mic1", 1) != 0)
            ok = 0;
        if (audio_set_any_volume(audio_find_selem(mixer, "Mic1 Boost"),
                                 "Mic1 Boost", 4) != 0)
            ok = 0;
        if (audio_set_any_volume(audio_find_selem(mixer, "ADC Gain"),
                                 "ADC Gain", 4) != 0)
            ok = 0;
        /* Read back what the hardware actually holds (r7 pattern). */
        long boost = -1, adc = -1;
        int mic_sw = -1;
        snd_mixer_elem_t *mic = audio_find_selem(mixer, "Mic1");
        if (mic) {
            if (snd_mixer_selem_has_capture_switch(mic))
                snd_mixer_selem_get_capture_switch(mic, SND_MIXER_SCHN_FRONT_LEFT, &mic_sw);
            else
                snd_mixer_selem_get_playback_switch(mic, SND_MIXER_SCHN_FRONT_LEFT, &mic_sw);
        }
        snd_mixer_elem_t *b = audio_find_selem(mixer, "Mic1 Boost");
        if (b) {
            if (snd_mixer_selem_has_capture_volume(b))
                snd_mixer_selem_get_capture_volume(b, SND_MIXER_SCHN_FRONT_LEFT, &boost);
            else
                snd_mixer_selem_get_playback_volume(b, SND_MIXER_SCHN_FRONT_LEFT, &boost);
        }
        snd_mixer_elem_t *a = audio_find_selem(mixer, "ADC Gain");
        if (a) {
            if (snd_mixer_selem_has_capture_volume(a))
                snd_mixer_selem_get_capture_volume(a, SND_MIXER_SCHN_FRONT_LEFT, &adc);
            else
                snd_mixer_selem_get_playback_volume(a, SND_MIXER_SCHN_FRONT_LEFT, &adc);
        }
        fprintf(stderr, "[audio] rec readback: Mic1 switch %s, Mic1 Boost %ld, ADC Gain %ld\n",
                mic_sw == 1 ? "on" : (mic_sw == 0 ? "off" : "?"), boost, adc);
        rc = ok ? 0 : -1;
    }
    snd_mixer_close(mixer);
    if (rc == 0)
        fprintf(stderr, "[audio] rec prepared: Mic1 cap on, Boost 4, ADC Gain 4\n");
    return rc;
}
