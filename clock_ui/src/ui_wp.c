/* ui_wp.c -- v1.9: wallpaper settings redesigned (user feedback 2026-11-30).
 * Layout: source dropdown (本地/网络) + auto-update interval dropdown,
 * buttons 随机壁纸 / 设为壁纸 / 网页上传（开热点） / 退出上传（回 WiFi）,
 * local file list + preview image.
 * Behaviour:
 *   - source=本地: wallpaper never changes by itself (no auto-update);
 *     tapping a list file only PREVIEWS it.
 *   - source=网络: a new random wallpaper is downloaded + applied
 *     automatically every auto-update interval (needs WiFi).
 *   - 随机壁纸: downloads a random image and PREVIEWS it only -- the
 *     overall wallpaper is untouched until 设为壁纸 is tapped.
 *   - 设为壁纸: applies the currently previewed image (local selection
 *     or random preview) as the wallpaper, persisted via
 *     WALLPAPER_CURRENT, so returning home keeps it (v1.9 bug fix -- the
 *     time screen used to watch the web-upload file and revert).
 * v2.0.6: A/B/C/F stores (see wallpaper.h / README). The local list
 * shows F members only (B lives in net/, scratch/staging files are
 * excluded); new button 保存网络壁纸 copies a previewed B image into
 * F. The one-time picsum_*.truecolor cache migration runs in build_wp.
 * v2.1: the list ALSO shows screenshots (.bmp only, newest first,
 * labelled "[截图] ...") from SCREENSHOT_DIR. They are outside
 * WALLPAPER_DIR, so they never count toward the F 50-file cap and are
 * never evicted by it; tapping one previews it (BMP loader) and
 * 设为壁纸 applies it like any local file. */
#include "common.h"
#include "screenshot.h"
#include "wallpaper.h"
#include "wifi.h"
#include "mode_sm.h"


static lv_obj_t *g_wp_src_dd = NULL;
static lv_obj_t *g_wp_auto_dd = NULL;
static const int auto_mins[] = {0, 5, 15, 30, 60};
/* v2.0.1: the four action buttons, saved so wp_sync_switch_ui() can
 * grey them out while a mode switch is running (called every poll tick
 * from ui_poll_cb -- the label can never go stale again). */
static lv_obj_t *g_wp_random_btn = NULL;
static lv_obj_t *g_wp_apply_btn = NULL;
static lv_obj_t *g_wp_ap_btn = NULL;
static lv_obj_t *g_wp_ap_exit_btn = NULL;
static lv_obj_t *g_wp_save_btn = NULL;   /* v2.0.6: 保存网络壁纸 (B -> F) */

/* v2.0.1: reflect the switch state on the buttons. While a switch runs
 * the buttons are visibly disabled (LV_STATE_DISABLED greys them in the
 * default theme) -- no more silent dead taps. The click callbacks below
 * still guard with mode_sm_active(), so even if the disabled state is
 * ever bypassed, a tap during a switch only shows "正在切换，请稍候". */
void wp_sync_switch_ui(void)
{
    if (!g_wp_ap_btn) return;
    int sw = mode_sm_active();
    /* v2.0.7 fix (found by the repaint suite: the save button redrew
     * ~12,276 px on EVERY tick): the save button used to be managed in
     * TWO places -- this loop cleared DISABLED on all 5 buttons, then
     * the save branch below added DISABLED back when the preview was
     * not from B. Every tick the button toggled enabled->disabled, and
     * each toggle invalidates it (the v2.0.3 status-label redraw bug,
     * same class). The save button is now owned EXCLUSIVELY by the
     * branch below; this loop only touches the other four. */
    lv_obj_t *btns[] = {g_wp_random_btn, g_wp_apply_btn, g_wp_ap_btn, g_wp_ap_exit_btn};
    for (int i = 0; i < 4; i++) {
        if (!btns[i]) continue;
        if (sw) lv_obj_add_state(btns[i], LV_STATE_DISABLED);
        else lv_obj_clear_state(btns[i], LV_STATE_DISABLED);
    }
    /* v2.0.6: the save button only makes sense when the preview comes
     * from B (a network image). When the preview is a local file it is
     * already in F -- grey the button out (the callback also guards,
     * so a tap can never save a duplicate). During a switch it is grey
     * too. This is the ONLY place that sets the save button's disabled
     * state, so it can never toggle against the loop above. */
    if (g_wp_save_btn) {
        if (sw) lv_obj_add_state(g_wp_save_btn, LV_STATE_DISABLED);
        else {
            char cur[256];
            pthread_mutex_lock(&g_lock); snprintf(cur, sizeof(cur), "%s", g_wp_preview_path); pthread_mutex_unlock(&g_lock);
            if (wp_is_net_path(cur)) lv_obj_clear_state(g_wp_save_btn, LV_STATE_DISABLED);
            else lv_obj_add_state(g_wp_save_btn, LV_STATE_DISABLED);
        }
    }
    /* v2.0.2: the two mode buttons also show the REAL mode every tick.
     * After a failed AP switch the mode is client again, so the enter
     * button must read "网页上传" (and work), and the exit button must
     * not look like there is an upload mode to exit from (board
     * 2026-11-30 23:09: after the failure both buttons kept their
     * AP-mode meaning on screen while the radio was back in client). */
    pthread_mutex_lock(&g_lock); int ap = g_ap_on; pthread_mutex_unlock(&g_lock);
    lv_obj_t *ap_l = lv_obj_get_child(g_wp_ap_btn, 0);
    if (ap_l) {
        const char *want = ap ? "已在上传模式" : "网页上传（开热点）";
        if (strcmp(lv_label_get_text(ap_l), want) != 0) lv_label_set_text(ap_l, want);
    }
    if (g_wp_ap_exit_btn) {
        lv_obj_t *ex_l = lv_obj_get_child(g_wp_ap_exit_btn, 0);
        if (ex_l) {
            const char *want = ap ? "退出上传（回 WiFi）" : "已在 WiFi 模式";
            if (strcmp(lv_label_get_text(ex_l), want) != 0) lv_label_set_text(ex_l, want);
        }
    }
}

/* v2.13: refresh the IP hint line -- live wlan0 IPv4 (STA or AP) +
 * upload URL, or "未联网，无 IP" when there is none. The text is only
 * written when it changed (same v2.0.3 rationale as the status label:
 * every lv_label_set_text invalidates unconditionally). Two lines on
 * purpose: the full URL would split mid-address if it wrapped at the
 * 360px list width, so the IP and the URL get their own line. */
void wp_ip_label_refresh(void)
{
    if (!g_wp_ip_label) return;
    char ip[64];
    char b[256];
    if (wp_ap_url(ip, sizeof(ip)))
        snprintf(b, sizeof(b), "本机 IP：%s\n访问 http://%s:8080 上传壁纸", ip, ip);
    else
        snprintf(b, sizeof(b), "未联网，无 IP");
    static char last[256] = "";
    if (strcmp(b, last) == 0) return;
    snprintf(last, sizeof(last), "%s", b);
    lv_label_set_text(g_wp_ip_label, b);
}

/* v2.0.1: write the live mode string into the status label. Called by
 * the button callbacks right after starting/refusing a switch; ui_poll_cb
 * rewrites it every tick while switching or in AP mode, so the label can
 * never get stuck on an old message (the v2.0 bug: it stayed on
 * "正忙，请稍等" after the thread had finished). */
static void wp_show_mode(void)
{
    char ms[192];
    mode_sm_status(ms, sizeof(ms));
    lv_label_set_text(g_wp_status, ms);
    wp_ip_label_refresh();   /* v2.13: a mode switch changes the IP at once */
}

static void wp_dropdown_font(lv_obj_t *dd)
{
    lv_obj_set_style_text_font(dd, FONT_CJK, 0);
    lv_obj_t *list = lv_dropdown_get_list(dd);
    if (list) lv_obj_set_style_text_font(list, FONT_CJK, 0);
}

void wp_src_dd_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_VALUE_CHANGED) return;
    lv_obj_t *dd = lv_event_get_target(e);
    int idx = lv_dropdown_get_selected(dd);
    g_wp_source_net = (idx == 1);
    wp_config_save();
    lv_label_set_text_fmt(g_wp_src_label, "壁纸来源：%s", g_wp_source_net ? "网络" : "本地");
    if (g_wp_source_net) {
        lv_label_set_text(g_wp_status, "来源：网络（按自动更新时间换壁纸）");
        /* switch to network: fetch one now so the user sees it work,
         * then the timer takes over. Only if an interval is set. */
        if (g_wp_auto_min > 0) {
            pthread_mutex_lock(&g_lock);
            if (!g_worker_busy && g_wifi_ok) {
                g_wp_random_apply = 1;
                /* v2.3: the download is for the home orientation. */
                g_wp_dl_orient = g_orient_portrait;
                g_wp_auto_last = time(NULL);
                pthread_mutex_unlock(&g_lock);
                lv_label_set_text(g_wp_status, "来源：网络，正在下载第一张随机壁纸...");
                run_thread(random_wallpaper_thread);
            } else pthread_mutex_unlock(&g_lock);
        }
    } else {
        lv_label_set_text(g_wp_status, "来源：本地（壁纸不自动变化，选一张预览后点“设为壁纸”）");
    }
}

void wp_auto_dd_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_VALUE_CHANGED) return;
    lv_obj_t *dd = lv_event_get_target(e);
    int idx = lv_dropdown_get_selected(dd);
    if (idx < 0 || idx > 4) idx = 0;
    g_wp_auto_min = auto_mins[idx];
    g_wp_auto_last = time(NULL);
    wp_config_save();
    char b[128];
    if (g_wp_auto_min == 0) snprintf(b, sizeof(b), "自动更新：已关闭");
    else snprintf(b, sizeof(b), "自动更新：每 %d 分钟换一张（来源为网络时）", g_wp_auto_min);
    lv_label_set_text(g_wp_status, b);
}

void wp_random_btn_cb(lv_event_t *e)
{
    (void)e;
    /* v2.0.1: never a bare "正忙，请稍等" -- say what is busy. */
    if (mode_sm_active()) { lv_label_set_text(g_wp_status, "正在切换，请稍候"); return; }
    pthread_mutex_lock(&g_lock);
    if (g_worker_busy) { pthread_mutex_unlock(&g_lock); lv_label_set_text(g_wp_status, "后台任务进行中（扫描/连接/下载），请稍等"); return; }
    int ok = g_wifi_ok;
    pthread_mutex_unlock(&g_lock);
    /* v2.0.3 (symptom C, board 2026-12-01 00:18): the gate used to read
     * only the cached g_wifi_ok -- after a mode-switch-back whose verdict
     * failed (e.g. 20s timeout while still ASSOCIATING), the flag stayed
     * 0 although wpa_supplicant completed seconds later, so the button
     * said "无网络" while the download thread (which just runs curl)
     * proceeded anyway and then reported "随机预览已就绪". Now the gate
     * probes the LIVE state (wifi_live_connected heals the flag on
     * success); if the gate says no network the download does NOT
     * start, so the two messages can no longer contradict each other. */
    if (!ok) ok = wifi_live_connected();
    if (!ok) { lv_label_set_text(g_wp_status, "无网络：请先联网再点随机壁纸"); return; }
    pthread_mutex_lock(&g_lock);
    g_wp_random_apply = 0;   /* preview only */
    /* v2.3: the download is for the home orientation. */
    g_wp_dl_orient = g_orient_portrait;
    pthread_mutex_unlock(&g_lock);
    lv_label_set_text(g_wp_status, "正在从 picsum.photos 下载随机壁纸（仅预览）...");
    run_thread(random_wallpaper_thread);
}

void wp_apply_btn_cb(lv_event_t *e)
{
    (void)e;
    /* v2.0.7 SNAPSHOT RULE: apply FROM THE SNAPSHOT (g_wp_preview_snap),
     * never from the original preview path. The snapshot holds exactly
     * the image the preview shows, even if the B file was overwritten
     * by a later download after the preview was taken (the v2.0.6 known
     * edge). The original path is only shown in the status line. */
    char cur[256], snap[256];
    pthread_mutex_lock(&g_lock);
    snprintf(cur, sizeof(cur), "%s", g_wp_preview_path);
    snprintf(snap, sizeof(snap), "%s", g_wp_preview_snap);
    pthread_mutex_unlock(&g_lock);
    if (!snap[0] || !file_exists(snap)) { lv_label_set_text(g_wp_status, "请先在列表里选一张，或点随机壁纸预览"); return; }
    /* v2.3: set-as-wallpaper guard -- the file's orientation letter
     * must match the current screen orientation. A _v file on a
     * landscape screen (or _h on a portrait screen) is refused with
     * a prompt to switch the screen first; only a matching
     * orientation can be set as wallpaper. */
    if (!wp_can_apply(snap)) {
        int need_portrait = wp_orient_of_path(snap) == 1;
        char b[160];
        snprintf(b, sizeof(b), "这张是%s壁纸，请先把屏幕切到%s，再点“设为壁纸”",
                 need_portrait ? "竖屏" : "横屏", need_portrait ? "竖屏" : "横屏");
        lv_label_set_text(g_wp_status, b);
        return;
    }
    if (wp_set_current(snap)) {
        char b[300]; snprintf(b, sizeof(b), "已设为壁纸：%s（返回首页保持不变）", cur[0] ? cur : snap);
        lv_label_set_text(g_wp_status, b);
    } else {
        lv_label_set_text(g_wp_status, "设为壁纸失败（文件损坏或格式不对）");
    }
}

/* v2.0.6: 保存网络壁纸 -- copy the currently previewed B image into
 * the local library (F) as saved_<ts>.jpg, then refresh the list.
 * Enabled only when the preview comes from B; when it is a local file
 * it is already in F, so the tap says "已在本地" and does nothing
 * (never a duplicate). A full F evicts the oldest file first, and the
 * status line says so.
 * v2.0.7 SNAPSHOT RULE: save FROM THE SNAPSHOT (g_wp_preview_snap),
 * never from the original B path -- the B file may already have been
 * overwritten by a later download; the snapshot holds exactly the
 * previewed image. The old "网络图片已不在缓存里（被新下载覆盖）"
 * message is gone for the same reason: the snapshot makes the cache
 * state irrelevant. */
void wp_save_net_btn_cb(lv_event_t *e)
{
    (void)e;
    if (mode_sm_active()) { lv_label_set_text(g_wp_status, "正在切换，请稍候"); return; }
    char cur[256], snap[256];
    pthread_mutex_lock(&g_lock);
    snprintf(cur, sizeof(cur), "%s", g_wp_preview_path);
    snprintf(snap, sizeof(snap), "%s", g_wp_preview_snap);
    pthread_mutex_unlock(&g_lock);
    if (!cur[0] || !wp_is_net_path(cur)) { lv_label_set_text(g_wp_status, "已在本地"); return; }
    if (!snap[0] || !file_exists(snap)) { lv_label_set_text(g_wp_status, "预览图片已失效，请重新预览"); return; }
    char dst[256]; int ev = 0;
    if (wp_store_save_to_local(snap, dst, sizeof(dst), &ev)) {
        wp_list_refresh();
        const char *base = strrchr(dst, '/');
        const char *name = base ? base + 1 : dst;   /* "saved_<ts>.jpg", ~26 bytes */
        char b[300];
        if (ev) snprintf(b, sizeof(b), "已保存到本地：%.64s（本地已满，已删除最旧一张）", name);
        else snprintf(b, sizeof(b), "已保存到本地：%.64s", name);
        lv_label_set_text(g_wp_status, b);
        log_add("save network wallpaper: saved to local library");
    } else {
        lv_label_set_text(g_wp_status, "保存失败");
    }
}

/* Local list tap: preview ONLY -- never touches the time-screen wallpaper.
 * v2.0.5: the whole preview goes through wp_preview_show(), which scales
 * the image into the preview's own buffer. The old code called
 * load_truecolor() here, which free()d g_wp_px and loaded the preview
 * image into it -- previewing a file silently replaced the time screen's
 * pixels in memory (the comment above claimed otherwise). That is fixed:
 * g_wp_px / g_wp_dsc are untouched by a preview now. The original path
 * is remembered so "设为壁纸" can apply it.
 * v2.1: screenshot rows show "[截图] <basename>" -- resolve them back
 * to SCREENSHOT_DIR/<basename> before previewing (the label is not a
 * path for those rows). */
void wp_list_btn_cb(lv_event_t *e)
{
    lv_obj_t *btn = lv_event_get_target(e);
    lv_obj_t *l = lv_obj_get_child(btn, 0);
    const char *label = lv_label_get_text(l);
    char path[512];
    /* "[截图] " is 9 bytes in UTF-8 ('[' + 截 + 图 + ']' + ' '). */
    if (strncmp(label, "[截图] ", 9) == 0)
        snprintf(path, sizeof(path), "%s/%s", SCREENSHOT_DIR, label + 9);
    else
        snprintf(path, sizeof(path), "%s", label);
    if (wp_preview_show(path)) {
        char b[300]; snprintf(b, sizeof(b), "已选预览：%s（点“设为壁纸”应用）", label);
        lv_label_set_text(g_wp_status, b);
    } else lv_label_set_text(g_wp_status, "壁纸文件损坏或尺寸不对");
}

/* v2.0.1: enter/exit web-upload mode via the main-thread mode switch
 * (src/mode_sm.c) -- NO worker thread any more. The switch is
 * non-blocking (one step per 200ms poll tick), force-restarts the driver
 * in both directions, shows the live state every tick, and always lands
 * in a defined state with the buttons working again. */
void wp_ap_btn_cb(lv_event_t *e)
{
    (void)e;
    if (mode_sm_active()) { log_add("mode: enter-upload ignored, switch in progress"); lv_label_set_text(g_wp_status, "正在切换，请稍候"); return; }
    if (mode_sm_is_ap()) { log_add("mode: enter-upload ignored, already in AP mode"); lv_label_set_text(g_wp_status, "已在网页上传模式（V3s-AP），手机连上热点自动弹出上传页"); return; }
    pthread_mutex_lock(&g_lock);
    if (g_worker_busy) { pthread_mutex_unlock(&g_lock); log_add("mode: enter-upload refused, worker busy (scan/connect/download)"); lv_label_set_text(g_wp_status, "后台任务进行中（扫描/连接/下载），请稍等"); return; }
    pthread_mutex_unlock(&g_lock);
    if (!mode_sm_start_ap()) { wp_show_mode(); return; }
    wp_show_mode();
}
void wp_ap_exit_btn_cb(lv_event_t *e)
{
    (void)e;
    if (mode_sm_active()) { log_add("mode: exit-upload ignored, switch in progress"); lv_label_set_text(g_wp_status, "正在切换，请稍候"); return; }
    /* v2.0.2: after a failed AP switch the mode is client, so this tap
     * is a no-op -- but it must SAY so in the log and on screen, and it
     * dismisses the failure notice. v2.0.1 returned silently and
     * ui_poll overwrote the label on the next tick, so the user saw
     * nothing at all (board 2026-11-30 23:09: "日志仅显示触摸坐标"). */
    if (!mode_sm_is_ap()) { log_add("mode: exit-upload ignored, not in AP mode (current=CLIENT)"); mode_sm_clear_fail(); lv_label_set_text(g_wp_status, "已在 WiFi 客户端模式"); return; }
    pthread_mutex_lock(&g_lock);
    if (g_worker_busy) { pthread_mutex_unlock(&g_lock); log_add("mode: exit-upload refused, worker busy (scan/connect/download)"); lv_label_set_text(g_wp_status, "后台任务进行中（扫描/连接/下载），请稍等"); return; }
    pthread_mutex_unlock(&g_lock);
    if (!mode_sm_start_client()) { wp_show_mode(); return; }
    wp_show_mode();
}

/* v2.0.6: rebuild the left list from the F library only. B files live
 * in the net/ subdir (never listed), and the scratch / staging files
 * (preview_tmp.truecolor, wallpaper.truecolor, current.truecolor) are
 * not members -- see wp_is_f_member(). Called from build_wp() and
 * after any F change (web-upload adopt, save-network-wallpaper). */
/* v2.1: screenshot rows, newest first. The names are timestamped
 * (screenshot_YYYYMMDD_HHMMSS.bmp), so a plain descending string sort
 * is newest-first. PPM files are excluded (BMP only). */
static int shot_name_cmp(const void *a, const void *b)
{
    return strcmp((const char *)b, (const char *)a);
}

void wp_list_refresh(void)
{
    if (!g_wp_list) return;
    lv_obj_clean(g_wp_list);
    DIR *d = opendir(WALLPAPER_DIR);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            char p[512]; snprintf(p, sizeof(p), "%s/%s", WALLPAPER_DIR, e->d_name);
            if (!wp_is_f_member(p)) continue;
            lv_list_add_btn(g_wp_list, NULL, p);
        }
        closedir(d);
    }
    /* v2.1: screenshots from SCREENSHOT_DIR also appear in the list
     * (BMP only, newest first, labelled "[截图] ..."). They live
     * outside WALLPAPER_DIR, so they are NOT counted toward the F
     * 50-file cap and are never evicted by it -- the cap only scans
     * WALLPAPER_DIR (see wp_local_count / wp_evict_oldest). */
    char shots[64][64];
    int nshot = 0;
    DIR *sd = opendir(SCREENSHOT_DIR);
    if (sd) {
        struct dirent *e;
        while ((e = readdir(sd)) != NULL && nshot < 64) {
            size_t l = strlen(e->d_name);
            if (l > 4 && strcasecmp(e->d_name + l - 4, ".bmp") == 0) {
                snprintf(shots[nshot], sizeof(shots[nshot]), "%s", e->d_name);
                nshot++;
            }
        }
        closedir(sd);
    }
    if (nshot > 1) qsort(shots, (size_t)nshot, sizeof(shots[0]), shot_name_cmp);
    for (int i = 0; i < nshot; i++) {
        char label[128];
        snprintf(label, sizeof(label), "[截图] %s", shots[i]);
        lv_list_add_btn(g_wp_list, NULL, label);
    }
    uint32_t cnt = lv_obj_get_child_cnt(g_wp_list);
    for (uint32_t i = 0; i < cnt; i++) lv_obj_add_event_cb(lv_obj_get_child(g_wp_list, i), wp_list_btn_cb, LV_EVENT_CLICKED, NULL);
}

void build_wp(void)
{
    scr_wp = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr_wp, lv_color_hex(0x101418), 0);
    mk_topbar(scr_wp, "壁纸设置");
    wp_config_load();   /* restore source + interval (v2.0.7: no ring index any more) */
    wp_migrate_stale_cache();   /* v2.0.6: once -- drop regenerable picsum_*.truecolor */
    g_wp_auto_last = time(NULL);

    mk_label(scr_wp, "壁纸来源：", FONT_CJK, 0xffffff, LV_ALIGN_TOP_LEFT, 20, 74);
    g_wp_src_dd = lv_dropdown_create(scr_wp);
    lv_dropdown_set_options(g_wp_src_dd, "本地\n网络");
    lv_obj_set_size(g_wp_src_dd, 160, 44);
    lv_obj_align(g_wp_src_dd, LV_ALIGN_TOP_LEFT, 130, 64);
    /* v2.2: EVENT_BUBBLE -- dropdown top (y=64) is inside the range a
     * top-strip swipe crosses before dy >= 40; without it a swipe
     * landing on a dropdown never reaches the toast handler. */
    lv_obj_add_flag(g_wp_src_dd, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_dropdown_set_selected(g_wp_src_dd, g_wp_source_net ? 1 : 0);
    wp_dropdown_font(g_wp_src_dd);
    lv_obj_add_event_cb(g_wp_src_dd, wp_src_dd_cb, LV_EVENT_VALUE_CHANGED, NULL);

    mk_label(scr_wp, "自动更新：", FONT_CJK, 0xffffff, LV_ALIGN_TOP_LEFT, 320, 74);
    g_wp_auto_dd = lv_dropdown_create(scr_wp);
    lv_dropdown_set_options(g_wp_auto_dd, "关闭\n5 分钟\n15 分钟\n30 分钟\n1 小时");
    lv_obj_set_size(g_wp_auto_dd, 160, 44);
    lv_obj_align(g_wp_auto_dd, LV_ALIGN_TOP_LEFT, 430, 64);
    lv_obj_add_flag(g_wp_auto_dd, LV_OBJ_FLAG_EVENT_BUBBLE);   /* v2.2: as above */
    int ai = 0;
    for (int i = 0; i < 5; i++) if (auto_mins[i] == g_wp_auto_min) ai = i;
    lv_dropdown_set_selected(g_wp_auto_dd, ai);
    wp_dropdown_font(g_wp_auto_dd);
    lv_obj_add_event_cb(g_wp_auto_dd, wp_auto_dd_cb, LV_EVENT_VALUE_CHANGED, NULL);

    g_wp_src_label = mk_label(scr_wp, g_wp_source_net ? "壁纸来源：网络" : "壁纸来源：本地",
                              FONT_CJK, 0xffffff, LV_ALIGN_TOP_LEFT, 620, 74);

    g_wp_random_btn = mk_btn(scr_wp, "随机壁纸", 20, 120, 150, 48, wp_random_btn_cb, NULL);
    g_wp_apply_btn = mk_btn(scr_wp, "设为壁纸", 190, 120, 150, 48, wp_apply_btn_cb, NULL);
    g_wp_ap_btn = mk_btn(scr_wp, "网页上传（开热点）", 360, 120, 220, 48, wp_ap_btn_cb, NULL);
    g_wp_ap_exit_btn = mk_btn(scr_wp, "退出上传（回 WiFi）", 600, 120, 160, 48, wp_ap_exit_btn_cb, NULL);

    g_wp_status = mk_label(scr_wp, "点列表选一张预览，或点随机壁纸", FONT_CJK, 0x00ff88, LV_ALIGN_TOP_LEFT, 20, 180);
    lv_label_set_long_mode(g_wp_status, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(g_wp_status, 760);

    /* v2.13: IP hint line between the status line and the list. Two
     * lines (IP, then the upload URL), 360 wide like the list so it
     * never reaches the preview box at x=420. The list moves down to
     * (20,268) 360x146 so status / IP / list never overlap even when
     * the status wraps to two lines (status bottom 224 = IP top). */
    g_wp_ip_label = mk_label(scr_wp, "", FONT_CJK, 0x00ff88, LV_ALIGN_TOP_LEFT, 20, 224);
    lv_label_set_long_mode(g_wp_ip_label, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(g_wp_ip_label, 360);
    wp_ip_label_refresh();

    g_wp_list = lv_list_create(scr_wp);
    lv_obj_set_size(g_wp_list, 360, 146);
    lv_obj_align(g_wp_list, LV_ALIGN_TOP_LEFT, 20, 268);
    /* fill the local list: F members only (see wp_list_refresh) */
    wp_list_refresh();
    g_wp_preview = lv_img_create(scr_wp);
    lv_obj_set_size(g_wp_preview, WP_PREVIEW_BOX_W, WP_PREVIEW_BOX_H);
    lv_obj_align(g_wp_preview, LV_ALIGN_TOP_LEFT, WP_PREVIEW_BOX_X, WP_PREVIEW_BOX_Y);
    /* v2.0.6: 保存网络壁纸 -- under the preview box; acts on the
     * previewed image, greyed out unless it comes from B. */
    g_wp_save_btn = mk_btn(scr_wp, "保存网络壁纸", 420, 424, 180, 44, wp_save_net_btn_cb, NULL);
    lv_obj_set_size(g_wp_preview, WP_PREVIEW_BOX_W, WP_PREVIEW_BOX_H);
    lv_obj_align(g_wp_preview, LV_ALIGN_TOP_LEFT, WP_PREVIEW_BOX_X, WP_PREVIEW_BOX_Y);
    /* v2.0.5: show the current wallpaper scaled in the preview (the old
     * code pointed it at &g_wp_dsc, 800x480, so only the top-left crop
     * was visible). build_time() already loaded it into g_wp_px;
     * g_cur_wallpaper is the path it loaded from. */
    if (g_wp_px) wp_preview_show(g_cur_wallpaper);
    mk_label(scr_wp, "设为壁纸后返回首页，壁纸保持不变", FONT_CJK, 0x888888, LV_ALIGN_TOP_LEFT, 20, 428);
}
