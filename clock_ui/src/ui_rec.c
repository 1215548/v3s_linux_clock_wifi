/* ui_rec.c -- v2.18: microphone recorder screen (scr_rec).
 *
 * Layout (800x480, content ends by y=420 per the v2.4 rule):
 *   y=64   big duration label (FONT_BIG, "00:00") + status label
 *   y=180  开始录制 / 暂停 / 继续 / 停止
 *   y=240  list header "录音列表（最多10条，超出覆盖最旧）"
 *   y=268  shared track list, 760x152 (scrolls), rows "name  mm:ss"
 *          tap a row to play it (aplay child), 删除 per row.
 *   (662,434) 130x40 back button via mk_topbar -> menu.
 *
 * Recording runs as an arecord child (same fork/exec pattern as
 * nes.c launching fceux): `arecord -D hw:0,0 -r 48000 -f S16_LE
 * -c 2 <file>`, no -d (stop is by signal). Before starting, the
 * mixer is prepared via audio_mixer_prepare_rec() (Mic1 cap on,
 * Mic1 Boost 4, ADC Gain 4, DAC on, Headphone per saved config) --
 * board-proven 2026-12-10: without those switches the record path
 * stays silent/EIO. If the mixer is unavailable the start is
 * refused (status "混音器：不可用"), never a crash.
 *
 * Pause = SIGSTOP on the arecord child, resume = SIGCONT; the
 * paused span is a gap in the recording (arecord's ring buffer
 * overruns while stopped and it recovers on resume -- this is the
 * ONE board-verification item for this screen: if arecord does not
 * survive SIGSTOP/SIGCONT + SIGTERM cleanly on the board, the
 * fallback is stop-and-start a new segment and concatenate on stop).
 * Stop = SIGTERM + waitpid (nes_kill_child: 1 s grace, then
 * SIGKILL); arecord finalizes the WAV header itself on SIGTERM.
 * After stop, the list is pruned to REC_MAX_FILES (oldest first).
 *
 * Playback is an aplay child (`aplay -D hw:0,0 <file>`); the same
 * 停止 button stops it. A 250 ms timer updates the duration label
 * and reaps children that exited on their own (natural end of
 * playback, or an arecord that died unexpectedly -> "录制失败").
 * Leaving the screen does not stop a recording: the child is
 * independent, and the timer keeps watching it.
 */
#include "common.h"
#include "ui_rec.h"
#include "ui_filelist.h"
#include "audio_rec.h"
#include "audio_mixer.h"
#include "nes.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define REC_ST_IDLE 0
#define REC_ST_RECORDING 1
#define REC_ST_PAUSED 2
#define REC_ST_PLAYING 3

static lv_obj_t *g_rec_dur = NULL;
static lv_obj_t *g_rec_status = NULL;
static lv_obj_t *g_rec_btn_start = NULL;
static lv_obj_t *g_rec_btn_pause = NULL;
static lv_obj_t *g_rec_btn_resume = NULL;
static lv_obj_t *g_rec_btn_stop = NULL;
static lv_obj_t *g_rec_list = NULL;

static int g_rec_state = REC_ST_IDLE;
static pid_t g_rec_pid = -1;
static char g_rec_path[512] = "";
static long g_rec_start_ms = 0;
static long g_rec_paused_total_ms = 0;
static long g_rec_pause_since_ms = 0;

static pid_t g_rec_play_pid = -1;
static int g_rec_play_idx = -1;
static long g_rec_play_start_ms = 0;
static long g_rec_play_total_sec = 0;

static rec_list_t g_rec_scan;
static track_item_t g_rec_items[REC_LIST_MAX];

/* List row callbacks (defined below rec_refresh_list). */
static void rec_play_cb(lv_event_t *e);
static void rec_del_cb(lv_event_t *e);

static void rec_set_status(const char *s)
{
    if (g_rec_status) lv_label_set_text(g_rec_status, s);
}

static void rec_sync_buttons(void)
{
    if (!g_rec_btn_start) return;
    int st = g_rec_state;
    /* IDLE: only 开始 enabled. RECORDING: 暂停+停止. PAUSED: 继续+停止.
     * PLAYING: only 停止 (stops playback). */
    if (st == REC_ST_IDLE) {
        lv_obj_clear_state(g_rec_btn_start, LV_STATE_DISABLED);
        lv_obj_add_state(g_rec_btn_pause, LV_STATE_DISABLED);
        lv_obj_add_state(g_rec_btn_resume, LV_STATE_DISABLED);
        lv_obj_add_state(g_rec_btn_stop, LV_STATE_DISABLED);
    } else if (st == REC_ST_RECORDING) {
        lv_obj_add_state(g_rec_btn_start, LV_STATE_DISABLED);
        lv_obj_clear_state(g_rec_btn_pause, LV_STATE_DISABLED);
        lv_obj_add_state(g_rec_btn_resume, LV_STATE_DISABLED);
        lv_obj_clear_state(g_rec_btn_stop, LV_STATE_DISABLED);
    } else if (st == REC_ST_PAUSED) {
        lv_obj_add_state(g_rec_btn_start, LV_STATE_DISABLED);
        lv_obj_add_state(g_rec_btn_pause, LV_STATE_DISABLED);
        lv_obj_clear_state(g_rec_btn_resume, LV_STATE_DISABLED);
        lv_obj_clear_state(g_rec_btn_stop, LV_STATE_DISABLED);
    } else {   /* PLAYING */
        lv_obj_add_state(g_rec_btn_start, LV_STATE_DISABLED);
        lv_obj_add_state(g_rec_btn_pause, LV_STATE_DISABLED);
        lv_obj_add_state(g_rec_btn_resume, LV_STATE_DISABLED);
        lv_obj_clear_state(g_rec_btn_stop, LV_STATE_DISABLED);
    }
}

static void rec_refresh_list(void)
{
    int n = audio_rec_scan(REC_DIR, &g_rec_scan);
    if (n < 0) n = 0;   /* missing dir == empty list */
    for (int i = 0; i < n; i++) {
        snprintf(g_rec_items[i].name, sizeof(g_rec_items[i].name),
                 "%s", g_rec_scan.items[i].name);
        snprintf(g_rec_items[i].path, sizeof(g_rec_items[i].path),
                 "%s", g_rec_scan.items[i].path);
        audio_fmt_mmss(g_rec_items[i].dur, sizeof(g_rec_items[i].dur),
                       g_rec_scan.items[i].duration_sec);
    }
    tracklist_refresh(g_rec_list, g_rec_items, n, 1, "暂无录音",
                      rec_play_cb, rec_del_cb, NULL);
}

/* --- list row callbacks (forward decls above) --- */
static void rec_play_cb(lv_event_t *e);
static void rec_del_cb(lv_event_t *e);

static void rec_update_dur_label(void)
{
    if (!g_rec_dur) return;
    char buf[16];
    if (g_rec_state == REC_ST_RECORDING) {
        long el = now_ms() - g_rec_start_ms - g_rec_paused_total_ms;
        audio_fmt_mmss(buf, sizeof(buf), el / 1000);
        lv_label_set_text(g_rec_dur, buf);
    } else if (g_rec_state == REC_ST_PAUSED) {
        long el = g_rec_pause_since_ms - g_rec_start_ms - g_rec_paused_total_ms;
        audio_fmt_mmss(buf, sizeof(buf), el / 1000);
        lv_label_set_text(g_rec_dur, buf);
    } else if (g_rec_state == REC_ST_PLAYING) {
        long el = (now_ms() - g_rec_play_start_ms) / 1000;
        char tot[16];
        audio_fmt_mmss(tot, sizeof(tot), g_rec_play_total_sec);
        audio_fmt_mmss(buf, sizeof(buf), el);
        char both[40];
        snprintf(both, sizeof(both), "%s / %s", buf, tot);
        lv_label_set_text(g_rec_dur, both);
    }
}

/* 250 ms tick: watch the children and update the duration label.
 * Runs even when another screen is showing (a recording keeps
 * going in the background); label writes are skipped then. */
static void rec_tick(lv_timer_t *t)
{
    (void)t;
    if (g_rec_state == REC_ST_RECORDING && g_rec_pid > 0) {
        int st;
        pid_t r = waitpid(g_rec_pid, &st, WNOHANG);
        if (r == g_rec_pid) {
            /* arecord died on its own (it only exits on signal or
             * error) -- report, do not pretend the file is fine. */
            g_rec_pid = -1;
            g_rec_state = REC_ST_IDLE;
            rec_set_status("录制失败");
            toast_msg("录制失败");
            rec_sync_buttons();
            rec_refresh_list();
            return;
        }
        if (r < 0 && errno == ECHILD) {
            g_rec_pid = -1;
            g_rec_state = REC_ST_IDLE;
            rec_set_status("录制失败");
            rec_sync_buttons();
            rec_refresh_list();
            return;
        }
    }
    if (g_rec_state == REC_ST_PLAYING && g_rec_play_pid > 0) {
        int st;
        pid_t r = waitpid(g_rec_play_pid, &st, WNOHANG);
        if (r == g_rec_play_pid || (r < 0 && errno == ECHILD)) {
            g_rec_play_pid = -1;
            g_rec_play_idx = -1;
            g_rec_state = REC_ST_IDLE;
            rec_set_status("就绪");
            rec_sync_buttons();
            return;
        }
    }
    if (lv_scr_act() == scr_rec) rec_update_dur_label();
}

static void rec_start_cb(lv_event_t *e)
{
    (void)e;
    if (g_rec_state != REC_ST_IDLE) return;
    /* 1. Mixer first: without Mic1/Boost/ADC open the record path
     * stays silent/EIO (board-proven). Refuse, never crash. */
    if (audio_mixer_prepare_rec(&g_audio_cfg) != 0) {
        rec_set_status("混音器：不可用");
        toast_msg("混音器不可用，无法录制");
        return;
    }
    /* 2. New file name (mkdir -p the dir inside). */
    char path[512];
    if (audio_rec_new_path(REC_DIR, path, sizeof(path)) != 0) {
        toast_msg("无法创建录音文件");
        return;
    }
    /* 3. Fork arecord (no -d: stop is by signal). */
    pid_t pid = fork();
    if (pid == 0) {
        audio_alsa_env_setup();
        execlp("arecord", "arecord", "-D", "hw:0,0",
               "-r", "48000", "-f", "S16_LE", "-c", "2", path,
               (char *)NULL);
        _exit(127);
    }
    if (pid < 0) {
        toast_msg("录制启动失败");
        return;
    }
    snprintf(g_rec_path, sizeof(g_rec_path), "%s", path);
    g_rec_pid = pid;
    g_rec_start_ms = now_ms();
    g_rec_paused_total_ms = 0;
    g_rec_state = REC_ST_RECORDING;
    rec_set_status("录制中");
    if (g_rec_dur) lv_label_set_text(g_rec_dur, "00:00");
    rec_sync_buttons();
    printf("[rec] recording to %s (pid %d)\n", path, (int)pid);
    fflush(stdout);
}

static void rec_pause_cb(lv_event_t *e)
{
    (void)e;
    if (g_rec_state != REC_ST_RECORDING || g_rec_pid <= 0) return;
    kill(g_rec_pid, SIGSTOP);
    g_rec_pause_since_ms = now_ms();
    g_rec_state = REC_ST_PAUSED;
    rec_set_status("已暂停");
    rec_sync_buttons();
}

static void rec_resume_cb(lv_event_t *e)
{
    (void)e;
    if (g_rec_state != REC_ST_PAUSED || g_rec_pid <= 0) return;
    g_rec_paused_total_ms += now_ms() - g_rec_pause_since_ms;
    kill(g_rec_pid, SIGCONT);
    g_rec_state = REC_ST_RECORDING;
    rec_set_status("录制中");
    rec_sync_buttons();
}

static void rec_stop_cb(lv_event_t *e)
{
    (void)e;
    if (g_rec_state == REC_ST_RECORDING || g_rec_state == REC_ST_PAUSED) {
        /* SIGTERM: arecord finalizes the WAV header itself.
         * nes_kill_child: 1 s grace, then SIGKILL. */
        nes_kill_child(g_rec_pid);
        g_rec_pid = -1;
        g_rec_state = REC_ST_IDLE;
        /* Prune to REC_MAX_FILES (oldest first) now that the new
         * file is saved. */
        int pruned = audio_rec_prune(REC_DIR, REC_MAX_FILES);
        char name[128] = "";
        const char *slash = strrchr(g_rec_path, '/');
        if (slash) snprintf(name, sizeof(name), "%s", slash + 1);
        char st[160];
        snprintf(st, sizeof(st), "已保存：%s", name);
        rec_set_status(st);
        if (g_rec_dur) {
            /* Show the saved file's length. */
            struct stat stt;
            char dur[16] = "00:00";
            if (stat(g_rec_path, &stt) == 0)
                audio_fmt_mmss(dur, sizeof(dur),
                               audio_wav_duration_sec((long)stt.st_size));
            lv_label_set_text(g_rec_dur, dur);
        }
        printf("[rec] stopped, saved %s (pruned %d old)\n", g_rec_path, pruned);
        fflush(stdout);
        rec_sync_buttons();
        rec_refresh_list();
    } else if (g_rec_state == REC_ST_PLAYING) {
        nes_kill_child(g_rec_play_pid);
        g_rec_play_pid = -1;
        g_rec_play_idx = -1;
        g_rec_state = REC_ST_IDLE;
        rec_set_status("就绪");
        rec_sync_buttons();
    }
}

static void rec_play_cb(lv_event_t *e)
{
    int idx = tracklist_cb_idx(e);
    if (idx < 0 || idx >= g_rec_scan.n) return;
    if (g_rec_state == REC_ST_RECORDING || g_rec_state == REC_ST_PAUSED) {
        toast_msg("正在录制，请先停止");
        return;
    }
    if (g_rec_state == REC_ST_PLAYING && g_rec_play_pid > 0) {
        nes_kill_child(g_rec_play_pid);
        g_rec_play_pid = -1;
    }
    const char *path = g_rec_scan.items[idx].path;
    pid_t pid = fork();
    if (pid == 0) {
        audio_alsa_env_setup();
        execlp("aplay", "aplay", "-D", "hw:0,0", path, (char *)NULL);
        _exit(127);
    }
    if (pid < 0) {
        toast_msg("播放启动失败");
        return;
    }
    g_rec_play_pid = pid;
    g_rec_play_idx = idx;
    g_rec_play_start_ms = now_ms();
    g_rec_play_total_sec = g_rec_scan.items[idx].duration_sec;
    g_rec_state = REC_ST_PLAYING;
    char st[160];
    snprintf(st, sizeof(st), "播放中：%s", g_rec_scan.items[idx].name);
    rec_set_status(st);
    rec_sync_buttons();
}

static void rec_del_cb(lv_event_t *e)
{
    int idx = tracklist_cb_idx(e);
    if (idx < 0 || idx >= g_rec_scan.n) return;
    /* Deleting the file that is playing: stop it first. */
    if (g_rec_state == REC_ST_PLAYING && idx == g_rec_play_idx &&
        g_rec_play_pid > 0) {
        nes_kill_child(g_rec_play_pid);
        g_rec_play_pid = -1;
        g_rec_play_idx = -1;
        g_rec_state = REC_ST_IDLE;
        rec_set_status("就绪");
        rec_sync_buttons();
    }
    if (unlink(g_rec_scan.items[idx].path) != 0) {
        toast_msg("删除失败");
        return;
    }
    printf("[rec] deleted %s\n", g_rec_scan.items[idx].path);
    fflush(stdout);
    rec_refresh_list();
}

void build_rec(void)
{
    scr_rec = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr_rec, lv_color_hex(0x101418), 0);
    /* Default back button (662,434) 130x40 -> menu. */
    mk_topbar(scr_rec, "咪头测试");

    /* --- duration (big digits) + status --- */
    g_rec_dur = lv_label_create(scr_rec);
    lv_label_set_text(g_rec_dur, "00:00");
    lv_obj_set_style_text_font(g_rec_dur, FONT_BIG, 0);
    lv_obj_set_style_text_color(g_rec_dur, lv_color_hex(0x00d4ff), 0);
    lv_obj_align(g_rec_dur, LV_ALIGN_TOP_LEFT, 20, 66);
    lv_obj_clear_flag(g_rec_dur, LV_OBJ_FLAG_CLICKABLE);
    g_rec_status = lv_label_create(scr_rec);
    lv_label_set_text(g_rec_status, "就绪");
    lv_obj_set_style_text_font(g_rec_status, FONT_CJK, 0);
    lv_obj_set_style_text_color(g_rec_status, lv_color_hex(0xaaaaaa), 0);
    lv_obj_align(g_rec_status, LV_ALIGN_TOP_LEFT, 20, 136);
    lv_obj_clear_flag(g_rec_status, LV_OBJ_FLAG_CLICKABLE);

    /* --- transport buttons (y=180) --- */
    g_rec_btn_start = mk_btn(scr_rec, "开始录制", 20, 180, 150, 44, rec_start_cb, NULL);
    lv_obj_add_flag(g_rec_btn_start, LV_OBJ_FLAG_EVENT_BUBBLE);
    g_rec_btn_pause = mk_btn(scr_rec, "暂停", 190, 180, 110, 44, rec_pause_cb, NULL);
    lv_obj_add_flag(g_rec_btn_pause, LV_OBJ_FLAG_EVENT_BUBBLE);
    g_rec_btn_resume = mk_btn(scr_rec, "继续", 320, 180, 110, 44, rec_resume_cb, NULL);
    lv_obj_add_flag(g_rec_btn_resume, LV_OBJ_FLAG_EVENT_BUBBLE);
    g_rec_btn_stop = mk_btn(scr_rec, "停止", 450, 180, 110, 44, rec_stop_cb, NULL);
    lv_obj_add_flag(g_rec_btn_stop, LV_OBJ_FLAG_EVENT_BUBBLE);

    /* --- list header + shared track list --- */
    mk_label(scr_rec, "录音列表（最多10条，超出覆盖最旧）", FONT_CJK, 0xaaaaaa,
             LV_ALIGN_TOP_LEFT, 20, 240);
    g_rec_list = tracklist_create(scr_rec, 20, 268, 760, 152);
    rec_refresh_list();
    rec_sync_buttons();

    /* 250 ms tick: duration label + child reaping. */
    lv_timer_create(rec_tick, 250, NULL);
}

void rec_enter(void)
{
    rec_refresh_list();
    if (g_rec_state == REC_ST_IDLE) rec_set_status("就绪");
    show(scr_rec);
}
