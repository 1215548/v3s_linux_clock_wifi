/* ui_audio.c -- v2.17: 音频设置 screen.
 * v2.18: the internet-radio placeholder is REMOVED entirely (user: too
 * much work to implement); the 咪头测试 / MP3播放 buttons now open
 * the real screens (scr_rec / scr_mp3) instead of showing a toast.
 *
 * Template: ui_clock.c (settings screen) + mk_topbar default back
 * button (662,434) 130x40 -> menu. Layout (800x480 landscape, content
 * ends by y=420 per the v2.4 rule -- the back button owns the
 * bottom-right corner):
 *   y=70   耳机音量 label + slider (0-63) + value label + - / + buttons
 *   y=140  静音 switch (on = muted; volume value is preserved)
 *   y=210  DAC switch (on = DAC on)
 *   y=280  耳机声源 read-only label "DAC" (fixed, not editable)
 *   y=350  咪头测试 / MP3播放 -- open the real recorder / player
 *          screens (ui_rec.c / ui_mp3.c). v2.19: 游戏时音频 dropdown
 *          （游戏声音 / 音乐）shares this row on the right -- the
 *          rows above are full and the status line owns y=400.
 *   y=400  混音器 status line (可用 / 不可用（音量设置不生效）)
 * Every change applies to the mixer immediately and saves
 * /data/audio.conf. If the mixer open/apply fails, the change is still
 * saved (the file is the shared contract with FCEUX r10) but the
 * status line shows 不可用 and a toast warns once per change.
 * All Chinese labels use FONT_CJK (mk_label/mk_btn set it; the slider
 * value label + status label set it explicitly). EVENT_BUBBLE on the
 * slider, switches and entry buttons (v2.9 lesson: new interactive
 * controls must not swallow the toast swipe-dismiss). */
#include "common.h"
#include "ui_audio.h"
#include "ui_rec.h"
#include "ui_mp3.h"
#include "audio_config.h"
#include "audio_mixer.h"

/* scr_audio is defined in common.c (like scr_chat/scr_wx/scr_games). */

static lv_obj_t *g_audio_slider = NULL;
static lv_obj_t *g_audio_vol_label = NULL;
static lv_obj_t *g_audio_mute_sw = NULL;
static lv_obj_t *g_audio_dac_sw = NULL;
static lv_obj_t *g_audio_game_dd = NULL;   /* v2.19: 游戏时音频 */
static lv_obj_t *g_audio_status = NULL;

/* Refresh the slider position, value label, switches and status line
 * from g_audio_cfg / g_audio_mixer_ok. Writes only when the text
 * changed (same guard style as clock_update_year_label). */
static void audio_refresh_ui(void)
{
    if (g_audio_slider)
        lv_slider_set_value(g_audio_slider, g_audio_cfg.headphone_vol, LV_ANIM_OFF);
    if (g_audio_vol_label) {
        static int last_vol = -1;
        if (g_audio_cfg.headphone_vol != last_vol) {
            last_vol = g_audio_cfg.headphone_vol;
            lv_label_set_text_fmt(g_audio_vol_label, "%d", g_audio_cfg.headphone_vol);
        }
    }
    if (g_audio_mute_sw) {
        if (lv_obj_has_state(g_audio_mute_sw, LV_STATE_CHECKED) == !g_audio_cfg.muted) {
            if (g_audio_cfg.muted) lv_obj_add_state(g_audio_mute_sw, LV_STATE_CHECKED);
            else lv_obj_clear_state(g_audio_mute_sw, LV_STATE_CHECKED);
        }
    }
    if (g_audio_dac_sw) {
        if (lv_obj_has_state(g_audio_dac_sw, LV_STATE_CHECKED) == !g_audio_cfg.dac_on) {
            if (g_audio_cfg.dac_on) lv_obj_add_state(g_audio_dac_sw, LV_STATE_CHECKED);
            else lv_obj_clear_state(g_audio_dac_sw, LV_STATE_CHECKED);
        }
    }
    if (g_audio_game_dd) {
        int want = g_audio_cfg.game_audio ? 1 : 0;
        if ((int)lv_dropdown_get_selected(g_audio_game_dd) != want)
            lv_dropdown_set_selected(g_audio_game_dd, want);
    }
    if (g_audio_status) {
        static int last_ok = -1;
        if (g_audio_mixer_ok != last_ok) {
            last_ok = g_audio_mixer_ok;
            lv_label_set_text(g_audio_status,
                              g_audio_mixer_ok ? "混音器：可用"
                                               : "混音器：不可用（音量设置不生效）");
        }
    }
}

/* Apply the live config to the mixer + save the file. On mixer
 * failure the status line shows 不可用 and a toast warns; the config
 * is still saved (the file is the shared contract). */
static void audio_apply_and_save(void)
{
    g_audio_mixer_ok = (audio_mixer_apply(&g_audio_cfg) == 0);
    if (!g_audio_mixer_ok) toast_msg("混音器不可用，音量设置不生效");
    audio_config_save();
    audio_refresh_ui();
}

static void audio_slider_cb(lv_event_t *e)
{
    (void)e;
    if (!g_audio_slider) return;
    g_audio_cfg.headphone_vol = (int)lv_slider_get_value(g_audio_slider);
    audio_apply_and_save();
}

static void audio_step_cb(lv_event_t *e)
{
    int dir = (int)(intptr_t)lv_event_get_user_data(e);
    int v = g_audio_cfg.headphone_vol + dir;
    if (v < AUDIO_VOL_MIN) v = AUDIO_VOL_MIN;
    if (v > AUDIO_VOL_MAX) v = AUDIO_VOL_MAX;
    if (v == g_audio_cfg.headphone_vol) return;
    g_audio_cfg.headphone_vol = v;
    audio_apply_and_save();
}

static void audio_mute_cb(lv_event_t *e)
{
    (void)e;
    if (!g_audio_mute_sw) return;
    g_audio_cfg.muted = lv_obj_has_state(g_audio_mute_sw, LV_STATE_CHECKED) ? 1 : 0;
    audio_apply_and_save();
}

static void audio_dac_cb(lv_event_t *e)
{
    (void)e;
    if (!g_audio_dac_sw) return;
    g_audio_cfg.dac_on = lv_obj_has_state(g_audio_dac_sw, LV_STATE_CHECKED) ? 1 : 0;
    audio_apply_and_save();
}

/* v2.19: 游戏时音频 -- 0 游戏声音 / 1 音乐（随机播放）。Saved like
 * every other row; takes effect on the next game launch (launch_nes
 * reads g_audio_cfg.game_audio). */
static void audio_game_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_VALUE_CHANGED) return;
    if (!g_audio_game_dd) return;
    g_audio_cfg.game_audio =
        (lv_dropdown_get_selected(g_audio_game_dd) == 1) ? 1 : 0;
    audio_apply_and_save();
}

/* v2.18: entry buttons to the real recorder / player screens
 * (rec_enter()/mp3_enter() refresh their lists, then show). */
static void audio_mic_cb(lv_event_t *e) { (void)e; rec_enter(); }
static void audio_mp3_cb(lv_event_t *e) { (void)e; mp3_enter(); }

void build_audio(void)
{
    scr_audio = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr_audio, lv_color_hex(0x101418), 0);
    /* Default back button (662,434) 130x40 -> menu. */
    mk_topbar(scr_audio, "音频设置");

    /* --- row 1: 耳机音量 (y=70) --- */
    mk_label(scr_audio, "耳机音量", FONT_CJK, 0xffffff, LV_ALIGN_TOP_LEFT, 20, 78);
    lv_obj_t *minus = mk_btn(scr_audio, "-", 150, 70, 48, 44, audio_step_cb, (void *)(intptr_t)-1);
    lv_obj_add_flag(minus, LV_OBJ_FLAG_EVENT_BUBBLE);
    g_audio_slider = lv_slider_create(scr_audio);
    lv_obj_set_size(g_audio_slider, 380, 24);
    lv_obj_align(g_audio_slider, LV_ALIGN_TOP_LEFT, 210, 80);
    lv_slider_set_range(g_audio_slider, AUDIO_VOL_MIN, AUDIO_VOL_MAX);
    lv_slider_set_value(g_audio_slider, g_audio_cfg.headphone_vol, LV_ANIM_OFF);
    lv_obj_add_event_cb(g_audio_slider, audio_slider_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_flag(g_audio_slider, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_t *plus = mk_btn(scr_audio, "+", 602, 70, 48, 44, audio_step_cb, (void *)(intptr_t)+1);
    lv_obj_add_flag(plus, LV_OBJ_FLAG_EVENT_BUBBLE);
    g_audio_vol_label = lv_label_create(scr_audio);
    lv_label_set_text_fmt(g_audio_vol_label, "%d", g_audio_cfg.headphone_vol);
    lv_obj_set_style_text_font(g_audio_vol_label, FONT_CJK, 0);
    lv_obj_set_style_text_color(g_audio_vol_label, lv_color_hex(0x00d4ff), 0);
    lv_obj_align(g_audio_vol_label, LV_ALIGN_TOP_LEFT, 662, 78);
    lv_obj_clear_flag(g_audio_vol_label, LV_OBJ_FLAG_CLICKABLE);

    /* --- row 2: 静音 (y=140) --- */
    mk_label(scr_audio, "静音", FONT_CJK, 0xffffff, LV_ALIGN_TOP_LEFT, 20, 148);
    g_audio_mute_sw = lv_switch_create(scr_audio);
    lv_obj_align(g_audio_mute_sw, LV_ALIGN_TOP_LEFT, 150, 140);
    lv_obj_add_event_cb(g_audio_mute_sw, audio_mute_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_flag(g_audio_mute_sw, LV_OBJ_FLAG_EVENT_BUBBLE);
    mk_label(scr_audio, "静音时音量值保留，取消静音后恢复", FONT_CJK, 0x888888,
             LV_ALIGN_TOP_LEFT, 230, 148);

    /* --- row 3: DAC (y=210) --- */
    mk_label(scr_audio, "DAC", FONT_CJK, 0xffffff, LV_ALIGN_TOP_LEFT, 20, 218);
    g_audio_dac_sw = lv_switch_create(scr_audio);
    lv_obj_align(g_audio_dac_sw, LV_ALIGN_TOP_LEFT, 150, 210);
    lv_obj_add_event_cb(g_audio_dac_sw, audio_dac_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_flag(g_audio_dac_sw, LV_OBJ_FLAG_EVENT_BUBBLE);
    mk_label(scr_audio, "关闭后无声音输出", FONT_CJK, 0x888888,
             LV_ALIGN_TOP_LEFT, 230, 218);

    /* --- row 4: 耳机声源 (y=280, read-only) --- */
    mk_label(scr_audio, "耳机声源", FONT_CJK, 0xffffff, LV_ALIGN_TOP_LEFT, 20, 288);
    mk_label(scr_audio, "DAC", FONT_CJK, 0x00d4ff, LV_ALIGN_TOP_LEFT, 150, 288);
    mk_label(scr_audio, "固定，不可修改", FONT_CJK, 0x888888,
             LV_ALIGN_TOP_LEFT, 230, 288);

    /* --- row 5: entries to the real screens (y=350) --- */
    lv_obj_t *mic = mk_btn(scr_audio, "咪头测试", 20, 350, 150, 44, audio_mic_cb, NULL);
    lv_obj_add_flag(mic, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_t *mp3 = mk_btn(scr_audio, "MP3播放", 190, 350, 150, 44, audio_mp3_cb, NULL);
    lv_obj_add_flag(mp3, LV_OBJ_FLAG_EVENT_BUBBLE);

    /* --- v2.19: 游戏时音频 dropdown, same row right side --- */
    mk_label(scr_audio, "游戏时音频", FONT_CJK, 0xffffff,
             LV_ALIGN_TOP_LEFT, 362, 364);
    g_audio_game_dd = lv_dropdown_create(scr_audio);
    lv_dropdown_set_options(g_audio_game_dd, "游戏声音\n音乐");
    lv_obj_set_size(g_audio_game_dd, 193, 44);
    lv_obj_align(g_audio_game_dd, LV_ALIGN_TOP_LEFT, 452, 350);
    lv_dropdown_set_selected(g_audio_game_dd,
                             g_audio_cfg.game_audio ? 1 : 0);
    /* FONT_CJK on the dropdown AND its list (ntp_dropdown_font
     * pattern in ui_clock.c): the default Montserrat has no CJK. */
    lv_obj_set_style_text_font(g_audio_game_dd, FONT_CJK, 0);
    lv_obj_t *dd_list = lv_dropdown_get_list(g_audio_game_dd);
    if (dd_list) lv_obj_set_style_text_font(dd_list, FONT_CJK, 0);
    lv_obj_add_event_cb(g_audio_game_dd, audio_game_cb,
                        LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_flag(g_audio_game_dd, LV_OBJ_FLAG_EVENT_BUBBLE);

    /* --- status line (y=400) --- */
    g_audio_status = lv_label_create(scr_audio);
    lv_label_set_text(g_audio_status, g_audio_mixer_ok ? "混音器：可用"
                                                       : "混音器：不可用（音量设置不生效）");
    lv_obj_set_style_text_font(g_audio_status, FONT_CJK, 0);
    lv_obj_set_style_text_color(g_audio_status, lv_color_hex(0xaaaaaa), 0);
    lv_obj_align(g_audio_status, LV_ALIGN_TOP_LEFT, 20, 406);
    lv_obj_clear_flag(g_audio_status, LV_OBJ_FLAG_CLICKABLE);

    audio_refresh_ui();
}
