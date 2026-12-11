/* ui_mp3.c -- v2.18: MP3 player screen (scr_mp3).
 *
 * Layout (800x480, content ends by y=420 per the v2.4 rule):
 *   y=66   now-playing label ("正在播放：<name>" / "未播放")
 *   y=110  elapsed label (FONT_BIG, "00:00 / 03:24")
 *   y=182  progress slider (v2.20, 0..total seconds, drag to seek)
 *          + 停止 button at its right (stops the player child)
 *   y=240  list header "音乐列表" (+ dir-missing hint when needed)
 *   y=268  shared track list, 760x152 (scrolls), rows "name  mm:ss"
 *          tap a row to play it. No delete buttons on music rows.
 *   (662,434) 130x40 back button via mk_topbar -> menu.
 *
 * The list is the SAME component as the recorder screen
 * (ui_filelist.c): same row layout, same duration display. Only
 * the data source differs (MP3 dir scan + head-only duration
 * probe, v2.21; entering a game stops manual playback)
 * and delete is recordings-only.
 *
 * Playback is a fork/exec of the SAME binary in its hidden player
 * mode: `v3s_clock_ui --play-mp3 <file> [start_sec]` (see main() +
 * audio_mp3.c; format sniffed by header, MP3 and AAC/M4A both).
 * v2.20 seek: dragging the progress slider and releasing kills
 * the player child and restarts it at the target second; elapsed
 * = seek offset + time since (re)start.
 * That keeps the UI responsive (decoding runs in another process)
 * and stop clean (SIGTERM -> the child drops its PCM buffer and
 * exits; the UI reaps it in the 250 ms tick). A natural end of the
 * file is detected the same way (waitpid WNOHANG in the tick).
 * If the music directory does not exist, the list stays empty and
 * a hint line shows the path.
 */
#include "common.h"
#include "ui_mp3.h"
#include "ui_filelist.h"
#include "audio_mp3.h"
#include "audio_rec.h"   /* audio_fmt_mmss (shared mm:ss formatter) */
#include "nes.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

static lv_obj_t *g_mp3_now = NULL;
static lv_obj_t *g_mp3_elapsed = NULL;
static lv_obj_t *g_mp3_slider = NULL;
static lv_obj_t *g_mp3_btn_stop = NULL;
static lv_obj_t *g_mp3_hint = NULL;
static lv_obj_t *g_mp3_list = NULL;

static mp3_list_t g_mp3_scan;
static track_item_t g_mp3_items[MP3_LIST_MAX];

static pid_t g_mp3_pid = -1;
static int g_mp3_idx = -1;
static long g_mp3_start_ms = 0;
static long g_mp3_start_offset = 0;  /* v2.20: seek offset, seconds */
static long g_mp3_total_sec = 0;
static int g_mp3_playing = 0;
static int g_mp3_dragging = 0;       /* v2.20: slider being dragged */

static void mp3_set_now(const char *s)
{
    if (g_mp3_now) lv_label_set_text(g_mp3_now, s);
}

/* List row callback (defined below mp3_refresh_list). */
static void mp3_play_cb(lv_event_t *e);

static void mp3_refresh_list(void)
{
    int n = audio_mp3_scan_dir(MP3_DIR, &g_mp3_scan);
    if (n < 0) {
        /* Directory missing/unreadable: empty list + hint line. */
        n = 0;
        if (g_mp3_hint)
            lv_label_set_text(g_mp3_hint, "目录不存在：/usr/create_by_E/music/");
    } else {
        if (g_mp3_hint) lv_label_set_text(g_mp3_hint, "");
    }
    for (int i = 0; i < n; i++) {
        snprintf(g_mp3_items[i].name, sizeof(g_mp3_items[i].name),
                 "%s", g_mp3_scan.items[i].name);
        snprintf(g_mp3_items[i].path, sizeof(g_mp3_items[i].path),
                 "%s", g_mp3_scan.items[i].path);
        audio_fmt_mmss(g_mp3_items[i].dur, sizeof(g_mp3_items[i].dur),
                       g_mp3_scan.items[i].duration_sec);
    }
    tracklist_refresh(g_mp3_list, g_mp3_items, n, 0, "暂无音乐文件",
                      mp3_play_cb, NULL, NULL);
}

/* List row callback (forward decl above). */
static void mp3_play_cb(lv_event_t *e);

/* Reset the progress UI to idle (stop / natural end / seek past
 * the end all land here). */
static void mp3_reset_progress(void)
{
    g_mp3_start_offset = 0;
    g_mp3_dragging = 0;
    mp3_set_now("未播放");
    if (g_mp3_elapsed) lv_label_set_text(g_mp3_elapsed, "00:00");
    if (g_mp3_slider) lv_slider_set_value(g_mp3_slider, 0, LV_ANIM_OFF);
    if (g_mp3_btn_stop) lv_obj_add_state(g_mp3_btn_stop, LV_STATE_DISABLED);
}

static void mp3_stop_child(void)
{
    if (g_mp3_pid > 0) {
        nes_kill_child(g_mp3_pid);
        g_mp3_pid = -1;
    }
    g_mp3_idx = -1;
    g_mp3_playing = 0;
    mp3_reset_progress();
}

/* v2.21: public stop for launch_nes() -- see ui_mp3.h. The kill
 * is synchronous (SIGTERM + grace + reap via nes_kill_child),
 * so the ALSA device is free before the game / shuffle child
 * starts; the two never overlap. */
void mp3_stop_playback(void)
{
    if (!g_mp3_playing && g_mp3_pid <= 0) return;
    printf("[mp3] stopping manual playback before game (pid %d)\n",
           (int)g_mp3_pid);
    fflush(stdout);
    mp3_stop_child();
}

void mp3_test_adopt_child(pid_t pid)
{
    g_mp3_pid = pid;
    g_mp3_idx = 0;
    g_mp3_playing = pid > 0;
}

int mp3_test_playing(void)
{
    return g_mp3_playing;
}

/* 250 ms tick: reap the player child when it ends on its own, and
 * update the elapsed label while playing. */
static void mp3_tick(lv_timer_t *t)
{
    (void)t;
    if (g_mp3_playing && g_mp3_pid > 0) {
        int st;
        pid_t r = waitpid(g_mp3_pid, &st, WNOHANG);
        if (r == g_mp3_pid || (r < 0 && errno == ECHILD)) {
            g_mp3_pid = -1;
            g_mp3_idx = -1;
            g_mp3_playing = 0;
            mp3_reset_progress();
            return;
        }
    }
    if (g_mp3_playing && lv_scr_act() == scr_mp3 && g_mp3_elapsed &&
        !g_mp3_dragging) {
        long el = g_mp3_start_offset +
                  (now_ms() - g_mp3_start_ms) / 1000;
        if (g_mp3_total_sec > 0 && el > g_mp3_total_sec)
            el = g_mp3_total_sec;
        char ebuf[16], tbuf[16], both[40];
        audio_fmt_mmss(ebuf, sizeof(ebuf), el);
        audio_fmt_mmss(tbuf, sizeof(tbuf), g_mp3_total_sec);
        snprintf(both, sizeof(both), "%s / %s", ebuf, tbuf);
        lv_label_set_text(g_mp3_elapsed, both);
        if (g_mp3_slider)
            lv_slider_set_value(g_mp3_slider, (int32_t)el, LV_ANIM_OFF);
    }
}

/* Start (or restart, for seek) playback of list item idx at
 * start_sec. Kills any current player child first -- one player
 * at a time, ALSA "default" is exclusive. */
static void mp3_start_playback(int idx, long start_sec)
{
    if (idx < 0 || idx >= g_mp3_scan.n) return;
    long total = g_mp3_scan.items[idx].duration_sec;
    start_sec = audio_mp3_clamp_seek(start_sec, total);
    if (total > 0 && start_sec >= total) {
        /* Seek to/past the end == played out. */
        if (g_mp3_playing) mp3_stop_child();
        return;
    }
    if (g_mp3_playing) {
        /* Restart for seek: kill the child but keep the now-
         * playing UI state (mp3_stop_child would reset it). */
        if (g_mp3_pid > 0) nes_kill_child(g_mp3_pid);
        g_mp3_pid = -1;
        g_mp3_playing = 0;
    }
    const char *path = g_mp3_scan.items[idx].path;
    char start_buf[24];
    snprintf(start_buf, sizeof(start_buf), "%ld", start_sec);
    /* Fork/exec our own binary in hidden player mode: exec it by
     * its /proc/self/exe path directly (works even when PATH is
     * odd); fall back to execlp by name if that cannot be read. */
    char self[512];
    ssize_t k = readlink("/proc/self/exe", self, sizeof(self) - 1);
    pid_t pid;
    if (k > 0) {
        self[k] = 0;
        pid = fork();
        if (pid == 0) {
            execl(self, self, "--play-mp3", path, start_buf,
                  (char *)NULL);
            _exit(127);
        }
    } else {
        pid = fork();
        if (pid == 0) {
            execlp("v3s_clock_ui", "v3s_clock_ui", "--play-mp3", path,
                   start_buf, (char *)NULL);
            _exit(127);
        }
    }
    if (pid < 0) {
        toast_msg("播放启动失败");
        mp3_reset_progress();
        return;
    }
    g_mp3_pid = pid;
    g_mp3_idx = idx;
    g_mp3_start_ms = now_ms();
    g_mp3_start_offset = start_sec;
    g_mp3_total_sec = total;
    g_mp3_playing = 1;
    char now[160];
    snprintf(now, sizeof(now), "正在播放：%s", g_mp3_scan.items[idx].name);
    mp3_set_now(now);
    if (g_mp3_slider) {
        lv_slider_set_range(g_mp3_slider, 0,
                            (int32_t)(total > 0 ? total : 1));
        lv_slider_set_value(g_mp3_slider, (int32_t)start_sec,
                            LV_ANIM_OFF);
    }
    if (g_mp3_btn_stop) lv_obj_clear_state(g_mp3_btn_stop, LV_STATE_DISABLED);
    printf("[mp3] playing %s from %ld s (pid %d)\n", path, start_sec,
           (int)pid);
    fflush(stdout);
}

static void mp3_play_cb(lv_event_t *e)
{
    int idx = tracklist_cb_idx(e);
    if (idx < 0 || idx >= g_mp3_scan.n) return;
    mp3_start_playback(idx, 0);
}

/* v2.20 progress slider: while dragging, the tick leaves the
 * slider and elapsed label alone and VALUE_CHANGED previews the
 * target time; on release, restart the player at that second. */
static void mp3_slider_pressed_cb(lv_event_t *e)
{
    (void)e;
    if (g_mp3_playing) g_mp3_dragging = 1;
}

static void mp3_slider_changed_cb(lv_event_t *e)
{
    (void)e;
    if (!g_mp3_dragging || !g_mp3_slider || !g_mp3_elapsed) return;
    long target = (long)lv_slider_get_value(g_mp3_slider);
    char ebuf[16], tbuf[16], both[40];
    audio_fmt_mmss(ebuf, sizeof(ebuf), target);
    audio_fmt_mmss(tbuf, sizeof(tbuf), g_mp3_total_sec);
    snprintf(both, sizeof(both), "%s / %s", ebuf, tbuf);
    lv_label_set_text(g_mp3_elapsed, both);
}

static void mp3_slider_released_cb(lv_event_t *e)
{
    (void)e;
    if (!g_mp3_dragging) return;
    g_mp3_dragging = 0;
    if (!g_mp3_playing || g_mp3_idx < 0 || !g_mp3_slider) return;
    long target = (long)lv_slider_get_value(g_mp3_slider);
    mp3_start_playback(g_mp3_idx, target);
}

static void mp3_stop_cb(lv_event_t *e)
{
    (void)e;
    if (g_mp3_playing) mp3_stop_child();
}

void build_mp3(void)
{
    scr_mp3 = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr_mp3, lv_color_hex(0x101418), 0);
    /* Default back button (662,434) 130x40 -> menu. */
    mk_topbar(scr_mp3, "MP3播放");

    /* --- now playing + elapsed --- */
    g_mp3_now = lv_label_create(scr_mp3);
    lv_label_set_text(g_mp3_now, "未播放");
    lv_obj_set_style_text_font(g_mp3_now, FONT_CJK, 0);
    lv_obj_set_style_text_color(g_mp3_now, lv_color_hex(0xffffff), 0);
    lv_obj_set_width(g_mp3_now, 740);
    lv_label_set_long_mode(g_mp3_now, LV_LABEL_LONG_DOT);
    lv_obj_align(g_mp3_now, LV_ALIGN_TOP_LEFT, 20, 70);
    lv_obj_clear_flag(g_mp3_now, LV_OBJ_FLAG_CLICKABLE);
    g_mp3_elapsed = lv_label_create(scr_mp3);
    lv_label_set_text(g_mp3_elapsed, "00:00");
    lv_obj_set_style_text_font(g_mp3_elapsed, FONT_BIG, 0);
    lv_obj_set_style_text_color(g_mp3_elapsed, lv_color_hex(0x00d4ff), 0);
    lv_obj_align(g_mp3_elapsed, LV_ALIGN_TOP_LEFT, 20, 108);
    lv_obj_clear_flag(g_mp3_elapsed, LV_OBJ_FLAG_CLICKABLE);

    /* --- v2.20 progress slider + stop button --- */
    g_mp3_slider = lv_slider_create(scr_mp3);
    lv_obj_set_size(g_mp3_slider, 580, 24);
    lv_obj_align(g_mp3_slider, LV_ALIGN_TOP_LEFT, 20, 184);
    lv_slider_set_range(g_mp3_slider, 0, 1);
    lv_slider_set_value(g_mp3_slider, 0, LV_ANIM_OFF);
    /* Bigger knob hit area for fingers on the 800x480 panel. */
    lv_obj_set_style_pad_all(g_mp3_slider, 12, LV_PART_KNOB);
    lv_obj_add_event_cb(g_mp3_slider, mp3_slider_pressed_cb,
                        LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(g_mp3_slider, mp3_slider_changed_cb,
                        LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(g_mp3_slider, mp3_slider_released_cb,
                        LV_EVENT_RELEASED, NULL);
    lv_obj_add_flag(g_mp3_slider, LV_OBJ_FLAG_EVENT_BUBBLE);
    g_mp3_btn_stop = mk_btn(scr_mp3, "停止", 620, 172, 110, 44, mp3_stop_cb, NULL);
    lv_obj_add_flag(g_mp3_btn_stop, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_add_state(g_mp3_btn_stop, LV_STATE_DISABLED);

    /* --- list header + hint + shared track list --- */
    mk_label(scr_mp3, "音乐列表", FONT_CJK, 0xaaaaaa,
             LV_ALIGN_TOP_LEFT, 20, 240);
    g_mp3_hint = lv_label_create(scr_mp3);
    lv_label_set_text(g_mp3_hint, "");
    lv_obj_set_style_text_font(g_mp3_hint, FONT_CJK, 0);
    lv_obj_set_style_text_color(g_mp3_hint, lv_color_hex(0xffaa55), 0);
    lv_obj_align(g_mp3_hint, LV_ALIGN_TOP_LEFT, 120, 240);
    lv_obj_clear_flag(g_mp3_hint, LV_OBJ_FLAG_CLICKABLE);
    g_mp3_list = tracklist_create(scr_mp3, 20, 268, 760, 152);
    mp3_refresh_list();

    /* 250 ms tick: elapsed label + child reaping. */
    lv_timer_create(mp3_tick, 250, NULL);
}

void mp3_enter(void)
{
    mp3_refresh_list();
    show(scr_mp3);
}
