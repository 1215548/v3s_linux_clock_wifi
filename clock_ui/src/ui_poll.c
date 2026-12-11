/* ui_poll.c -- moved verbatim from main_clock.c (v1.1); no behaviour change. */
#include "common.h"
#include "wifi.h"
#include "mode_sm.h"
#include "wallpaper.h"
#include "touch_cal.h"
#include "dbg.h"
#include "net.h"   /* v2.5: ntp_try_once_async (auto-sync on connect) */
#include "weather.h"      /* v2.11: wx_auto_due / wx_refresh_async */
#include "ui_weather.h"   /* v2.11: ui_weather_on_enter / ui_weather_poll_tick */

/* v2.0.3: guarded writer for the wallpaper status label (see the scr_wp
 * branch). lv_label_set_text invalidates unconditionally, so a per-tick
 * write of the same string redraws the 760px label forever. */
static void wp_set_status_guarded(const char *s)
{
    /* v2.1: 320 bytes -- the AP-mode status now appends the manual URL
     * ("手动连接：http://<ip>:8080"), so 192 is no longer enough. */
    static char last[320] = "";
    if (!g_wp_status) return;
    if (strcmp(last, s) != 0) {
        snprintf(last, sizeof(last), "%s", s);
        lv_label_set_text(g_wp_status, s);
    }
}


void ui_poll_cb(lv_timer_t *t)
{
    (void)t;
    static int boot_started = 0;
    if (!boot_started) { boot_started = 1; return; }
    /* v2.0.1: mode-switch state machine + worker-busy watchdog run on
     * EVERY tick regardless of which screen is showing, so a switch
     * keeps advancing even if the user leaves the wallpaper screen
     * mid-switch (the old AP threads kept running too, but nothing
     * watched them -- here the tick IS the watchdog). During boot the
     * switch machine is idle, so this is a no-op there. */
    if (mode_sm_active()) mode_sm_tick();
    worker_busy_watchdog();
    /* v2.0.3: while the AP is up, watch the dhcp_server handshake log
     * for completed leases (board 2026-12-01 01:00: OFFER went out but
     * no ACK came back, phone stayed on 169.254.x). Runs every tick
     * regardless of screen; the watch itself only reads new lines from
     * /tmp/dhcp.log, and stays silent if the file does not exist (old
     * dhcp_server binary). Never fails the switch, never tears the AP
     * down -- see dhcp_lease_watch_tick. */
    if (g_ap_on && !mode_sm_active()) dhcp_lease_watch_tick(now_ms(), "/tmp/dhcp.log");
    /* v2.0.2: a driver reload (worker thread or boot SM) lets kernel
     * printk draw into fb0 via fbcon -- repaint the whole active screen
     * once so no kernel text stays visible. The flag is set by
     * wifi_reset_driver / wifi_sm_tick (LOADING); the actual LVGL call
     * happens here, on the UI thread only. */
    {
        pthread_mutex_lock(&g_lock);
        int rp = g_need_repaint; g_need_repaint = 0;
        pthread_mutex_unlock(&g_lock);
        if (rp && lv_scr_act()) lv_obj_invalidate(lv_scr_act());
    }
    /* v2.0.4: web-upload adoption runs on EVERY tick regardless of
     * screen (see wp_upload_watch_tick in wallpaper.c) -- the v2.0.3
     * check lived only in the scr_time branch, so an upload landing
     * while the user was on scr_wp was never noticed until they happened
     * to go home. Only stat() calls when nothing changed. */
    wp_upload_watch_tick();
    /* v2.1: global toast live lines (network + date/time) -- cheap,
     * updates only when the text changed (see toast_tick). */
    toast_tick();
    /* v2.3: watch ui.conf for changes made outside this process (the
     * wallpaper server rewrites it on POST /orient) -- a web-side
     * orientation change rotates the home screen too. */
    ui_config_watch_tick();
    /* v2.5: on a fresh connection (g_wifi_ok 0->1), try one NTP sync
     * BEFORE the warm-up below. The board has no RTC: after a power
     * cycle the clock sits at 1970 until NTP runs, and curl's HTTPS
     * cert check fails on a 1970 clock, so the warm-up downloads
     * failed with "curl failed" (board 2026-12-01 21:19) even though
     * WiFi was up. The transition fires for both the network-settings
     * connect flow and the mode-switch CLIENT path (both set
     * g_wifi_ok=1; the switch clears it to 0 first), and re-fires
     * after an AP round-trip, since the switch clears the flag.
     * The call itself is a no-op while a sync already runs. */
    /* v2.3: once networking first succeeds, warm both B caches (one
     * wallpaper per orientation) so a later orientation switch reads
     * local files instead of waiting on the network. Once per boot. */
    {
        static int prev_ok = 0;
        pthread_mutex_lock(&g_lock);
        int ok = g_wifi_ok, warmed = g_wp_warmed;
        pthread_mutex_unlock(&g_lock);
        if (ok && !prev_ok) {
            ntp_try_once_async();
            log_add("ntp: auto sync on connect");
            /* v2.15: the connect sync also stamps the periodic timer
             * (same as a manual sync: the next automatic sync is one
             * full interval away, not "due at once" because g_ntp_last
             * is still 0/stale). */
            pthread_mutex_lock(&g_lock);
            g_ntp_last = time(NULL);
            pthread_mutex_unlock(&g_lock);
            /* v2.13: STA mode can serve the web upload page too -- the
             * server binds INADDR_ANY, so the hotspot-assigned IP works
             * as well as the AP address. Start it here (once per
             * transition) if it is not already running; the AP flow
             * (kill on exit, restart on entry) is untouched. */
            mode_sm_ensure_wallpaper_server();
        }
        prev_ok = ok;
        if (ok && !warmed) wp_warm_both_start();
    }
    /* v2.11: weather auto-refresh -- every auto_min (default 30) while
     * online, screen-independent like the warm-up above. wx_auto_due()
     * also requires a key and an idle worker; wx_refresh_async()
     * stamps the timer on launch, so a manual / city-switch refresh
     * pushes the next automatic one out. */
    if (wx_auto_due()) wx_refresh_async();
    /* v2.14: network auto-update -- moved OUT of the scr_wp branch
     * (board 2026-12-06, v2.13): the check used to live only in the
     * wallpaper-screen branch below, so it ran only while the user
     * was ON the wallpaper screen -- on the home screen the interval
     * never fired and nothing ever downloaded until the user happened
     * to enter the settings page (where it fired at once, since
     * g_wp_auto_last was stale). Same class of bug as the v2.0.4
     * web-upload adoption and the v2.3 worker handoff, both already
     * moved to every tick. Now it runs on EVERY tick regardless of
     * screen, next to the weather auto-refresh above, with all the
     * old guards unchanged: source=网络 + interval set + worker idle
     * + WiFi up (cached flag first, live probe if 0; offline stamps
     * the timer and retries next interval instead of firing a
     * download into a dead link). The status text still goes through
     * wp_set_status_guarded, which is a no-op off the wallpaper
     * screen (it returns early when !g_wp_status). */
    {
        pthread_mutex_lock(&g_lock);
        int au_busy = g_worker_busy;
        pthread_mutex_unlock(&g_lock);
        if (g_wp_source_net && g_wp_auto_min > 0 && !au_busy) {
            long now_t = time(NULL);
            if (now_t - g_wp_auto_last >= (long)g_wp_auto_min * 60) {
                pthread_mutex_lock(&g_lock);
                int ok = g_wifi_ok;
                pthread_mutex_unlock(&g_lock);
                if (!ok) ok = wifi_live_connected();
                if (!ok) {
                    pthread_mutex_lock(&g_lock);
                    g_wp_auto_last = now_t;   /* offline: retry next interval */
                    pthread_mutex_unlock(&g_lock);
                } else {
                    pthread_mutex_lock(&g_lock);
                    g_wp_random_apply = 1;
                    /* v2.3: the download is for the home orientation
                     * (the B file + URL follow it). */
                    g_wp_dl_orient = g_orient_portrait;
                    g_wp_auto_last = now_t;
                    pthread_mutex_unlock(&g_lock);
                    wp_set_status_guarded("自动更新：正在下载随机壁纸...");
                    run_thread(random_wallpaper_thread);
                }
            }
        }
    }
    /* v2.15: NTP periodic sync -- the 2026-11-30 "sync every 30 min
     * while online" requirement, whose interval half was never built
     * (board 2026-12-07, v2.14: the clock ran several seconds fast
     * overnight because NTP only fired once on connect and the board
     * has no RTC). Runs on EVERY tick regardless of screen, next to
     * the weather auto-refresh and the wallpaper auto-update above:
     * interval set + no attempt running + due + WiFi up (cached flag
     * first, live probe if 0). On trigger the timer is stamped first,
     * so a failed attempt still retries one interval later; offline
     * stamps the timer too and retries next interval (same rule as
     * the wallpaper offline path). The log line is distinct from the
     * connect sync ("ntp: auto sync on connect") so the two can be
     * told apart in /tmp/clockui.log. */
    {
        pthread_mutex_lock(&g_lock);
        int ntp_running = g_ntp_running;
        pthread_mutex_unlock(&g_lock);
        if (g_ntp_auto_min > 0 && !ntp_running) {
            long now_t = time(NULL);
            if (now_t - g_ntp_last >= (long)g_ntp_auto_min * 60) {
                pthread_mutex_lock(&g_lock);
                int ok = g_wifi_ok;
                pthread_mutex_unlock(&g_lock);
                if (!ok) ok = wifi_live_connected();
                if (!ok) {
                    pthread_mutex_lock(&g_lock);
                    g_ntp_last = now_t;   /* offline: retry next interval */
                    pthread_mutex_unlock(&g_lock);
                } else {
                    pthread_mutex_lock(&g_lock);
                    g_ntp_last = now_t;
                    pthread_mutex_unlock(&g_lock);
                    char nb[64];
                    snprintf(nb, sizeof(nb), "ntp: periodic sync (interval %dm)", g_ntp_auto_min);
                    log_add(nb);
                    ntp_try_once_async();
                }
            }
        }
    }
    /* v2.3: the worker's wallpaper handoff runs on EVERY tick
     * regardless of screen (moved out of the scr_wp branch -- the
     * auto-update download can finish while the user is on any
     * screen, and the old code only noticed it on scr_wp). The
     * status text is still only shown on scr_wp (guarded writer);
     * the preview / apply themselves are screen-independent. */
    {
        pthread_mutex_lock(&g_lock);
        char pend[256]; snprintf(pend, sizeof(pend), "%s", g_pending_wallpaper); g_pending_wallpaper[0] = 0;
        pthread_mutex_unlock(&g_lock);
        if (pend[0]) {
            if (wp_set_current(pend)) {
                /* v2.0.5: preview scaled via the single entry (it also
                 * records pend in g_wp_preview_path). wp_set_current
                 * already pointed g_time_bg at the new descriptor
                 * when the orientation matches; when it does not
                 * match, the home background stays untouched. */
                wp_preview_show(pend);
            } else {
                wp_set_status_guarded("壁纸应用失败（文件损坏）");
            }
        }
        pthread_mutex_lock(&g_lock);
        char prev[256]; snprintf(prev, sizeof(prev), "%s", g_pending_preview); g_pending_preview[0] = 0;
        pthread_mutex_unlock(&g_lock);
        if (prev[0] && !wp_preview_show(prev)) {
            wp_set_status_guarded("壁纸预览失败（文件损坏）");
        }
    }
    /* v2.2 (item 1b): screen-entry detection. The file-static tracker
     * lives AFTER the boot_started guard above, so the priming call
     * (which returns at the guard) does not consume an entry: the
     * first real tick after the guard sees last_scr == NULL and
     * records the current screen without refreshing. Entering the
     * time-setting screen refreshes its calendar + rollers + year
     * label from the live system time (the user may have left it
     * while an NTP sync moved the clock). Refresh is entry-only, so
     * it cannot clobber a selection in progress. */
    {
        static lv_obj_t *last_scr = NULL;
        lv_obj_t *cur_scr = lv_scr_act();
        if (cur_scr != last_scr) {
            last_scr = cur_scr;
            if (cur_scr == scr_clock) clock_refresh_from_system();
            /* v2.11: entering the weather screen refreshes when there
             * is no data, or when the data is older than the auto
             * interval (offline keeps showing the cache). */
            if (cur_scr == scr_wx) ui_weather_on_enter();
        }
    }
    /* 开机进度 */
    if (lv_scr_act() == scr_boot) {
        g_boot_pct += 4;
        if (g_boot_pct > 100) g_boot_pct = 100;
        lv_bar_set_value(g_boot_bar, g_boot_pct, LV_ANIM_OFF);
        lv_label_set_text_fmt(g_boot_label, "正在启动... %d%%", g_boot_pct);
        if (g_boot_pct >= 100) {
            TR(30, "boot 100%%, switching to scr_conn=%p", (void *)scr_conn);
            show(scr_conn);
            /* v1.6: NO thread. WiFi/8723 was OFF during the whole boot bar;
             * the state machine (main thread, one short step per tick)
             * starts now, on scr_conn. */
            wifi_sm_start();
            TR(31, "show(scr_conn) done, wifi state machine started (no thread)");
        }
        return;
    }
    /* 连接中界面：刷日志与状态 + 推进 WiFi 状态机 */
    if (lv_scr_act() == scr_conn) {
        /* v1.6: the boot path is thread-free now, but keep the first-4
         * poll trace -- if it ever dies here, the log label update is
         * the suspect, not WiFi. */
        static int conn_iters = 0;
        if (conn_iters < 4) {
            pthread_mutex_lock(&g_lock);
            int _d = g_wifi_done, _o = g_wifi_ok;
            char _st[128]; snprintf(_st, sizeof(_st), "%s", g_wifi_status);
            pthread_mutex_unlock(&g_lock);
            TR(36, "scr_conn poll iter %d: done=%d ok=%d status=%s", conn_iters, _d, _o, _st);
        }
        conn_iters++;
        pthread_mutex_lock(&g_lock);
        char logcopy[8192]; snprintf(logcopy, sizeof(logcopy), "%s", g_log);
        char st[128]; snprintf(st, sizeof(st), "%s", g_wifi_status);
        char ssid[64]; snprintf(ssid, sizeof(ssid), "%s", g_wifi_ssid);
        pthread_mutex_unlock(&g_lock);
        /* 只显示最后 ~10 行 */
        const char *tail = logcopy;
        int lines = 0; for (const char *p = logcopy; *p; p++) if (*p == '\n') lines++;
        if (lines > 10) { int skip = lines - 10; const char *p = logcopy; while (skip-- > 0) { p = strchr(p, '\n'); if (p) p++; else break; } if (p) tail = p; }
        lv_label_set_text(g_conn_log, tail);
        if (ssid[0]) lv_label_set_text_fmt(g_conn_status, "%s ssid:%s", st, ssid);
        else lv_label_set_text(g_conn_status, st);
        /* v1.6: one state-machine step per tick (main thread). */
        if (wifi_sm_active()) wifi_sm_tick();
        /* v2.1: auto-jump -- the 进入菜单 button is gone. Success jumps
         * to scr_time immediately; a timeout shows the reason for 2s
         * first, then jumps (WiFi + driver are already off by then,
         * as in v1.6). g_wifi_done is set by every DONE path. */
        if (!wifi_sm_active() && g_wifi_done) {
            int ok;
            pthread_mutex_lock(&g_lock); ok = g_wifi_ok; pthread_mutex_unlock(&g_lock);
            if (ok) {
                show(scr_time);
            } else {
                static long jump_at = 0;
                long now = now_ms();
                if (jump_at == 0) jump_at = now + 2000;
                else if (now >= jump_at) { jump_at = 0; show(scr_time); }
            }
        }
        return;
    }
    /* 时间界面：刷时间
     * v1.9: wallpaper persistence fix. The time screen shows
     * WALLPAPER_CURRENT only (the file "设为壁纸" / auto-update write).
     * v2.0.4: the web-upload adoption no longer lives here -- it runs on
     * every tick via wp_upload_watch_tick() above, so a fresh upload is
     * adopted while the user is still on the wallpaper screen (within
     * ~200ms), not only when they happen to come home. This branch only
     * reloads if CURRENT itself changed while on another screen. */
    if (lv_scr_act() == scr_time) {
        time_t now = time(NULL); struct tm tmv; localtime_r(&now, &tmv);
        static const char *wd[] = {"星期日","星期一","星期二","星期三","星期四","星期五","星期六"};
        /* v2.0.3: lv_label_set_text invalidates the label unconditionally
         * (lvgl/src/widgets/lv_label.c) -- setting the same "HH:MM:SS"
         * string 5x/second redrew the clock label for nothing. Only
         * write when the text actually changed (same pattern as the
         * menu touch readout / net status line below). */
        static char last_time[16] = "", last_date[64] = "";
        char tb[16], db[64];
        snprintf(tb, sizeof(tb), "%02d:%02d:%02d", tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
        snprintf(db, sizeof(db), "%04d年%02d月%02d日 %s", tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday, wd[tmv.tm_wday]);
        if (strcmp(last_time, tb) != 0) {
            snprintf(last_time, sizeof(last_time), "%s", tb);
            lv_label_set_text(g_time_label, tb);
            /* v2.1: the shadow copies track the same text */
            if (g_time_label_shadow) lv_label_set_text(g_time_label_shadow, tb);
        }
        if (strcmp(last_date, db) != 0) {
            snprintf(last_date, sizeof(last_date), "%s", db);
            lv_label_set_text(g_date_label, db);
            if (g_date_label_shadow) lv_label_set_text(g_date_label_shadow, db);
        }
        /* v2.1: hide the tap hint / end a temporary reveal after 3s */
        home_hint_tick(now_ms());
        /* v2.0.4: the web-upload adoption used to live here (scr_time
         * only) -- it now runs on every tick via wp_upload_watch_tick()
         * above, so an upload is adopted while the user is still on the
         * wallpaper screen / mid-switch. What stays here: if CURRENT
         * itself changed (设为壁纸 / auto-update applied while on
         * another screen), reload the time-screen background. */
        static time_t last_cur_mtime = 0;
        char curp[256];
        wp_current_path(g_orient_portrait, curp, sizeof(curp));
        struct stat cst;
        time_t cur_mtime = 0;
        if (stat(curp, &cst) == 0 && cst.st_size == WALLPAPER_SIZE) cur_mtime = cst.st_mtime;
        if (cur_mtime != 0 && cur_mtime != last_cur_mtime) {
            last_cur_mtime = cur_mtime;
            wp_home_bg_apply();
        }
        return;
    }
    /* 网络界面：扫描结果进列表；状态行只反映真实连接状态。
     * v1.9: the old code printed "已连接 %s" (selected SSID) whenever
     * g_wifi_ok was still set from the boot connection -- a lie when the
     * user had only tapped a new SSID. Now the label is synced from
     * g_wifi_status, which only the connect threads / state machine set,
     * and "已连接 <ssid>" is only written after COMPLETED + IP are
     * verified (see connect_new_thread / wifi_connect_saved_inner). */
    if (lv_scr_act() == scr_net) {
        pthread_mutex_lock(&g_lock);
        int sd = g_scan_done, n = g_scan_n;
        char st[192]; snprintf(st, sizeof(st), "%s", g_wifi_status);
        pthread_mutex_unlock(&g_lock);
        if (sd) {
            lv_obj_clean(g_net_list);
            g_net_sel_btn = NULL; g_sel_ssid[0] = 0;
            pthread_mutex_lock(&g_lock);
            for (int i = 0; i < g_scan_n; i++) {
                lv_obj_t *b = lv_list_add_btn(g_net_list, NULL, g_scan_list[i]);
                lv_obj_t *lb = lv_obj_get_child(b, 0);   /* v1.1: SSID may be Chinese */
                if (lb) lv_obj_set_style_text_font(lb, FONT_CJK, 0);
                lv_obj_add_event_cb(b, net_list_btn_cb, LV_EVENT_CLICKED, NULL);
            }
            pthread_mutex_unlock(&g_lock);
            char sb[128];
            /* v1.9.3: a scan that found nothing must say so -- the old
             * list was already cleared at tap time, never show it. */
            if (n == 0) snprintf(sb, sizeof(sb), "未扫描到热点");
            else snprintf(sb, sizeof(sb), "扫描到 %d 个热点，点一个输入密码", n);
            set_status(sb);
            pthread_mutex_lock(&g_lock); g_scan_done = 0; pthread_mutex_unlock(&g_lock);
            snprintf(st, sizeof(st), "%s", sb);
        }
        /* sync the status line from the real state (only when it changed) */
        /* v2.0.1: while a mode switch runs, the status line shows the
         * live mode string ("正在切换…") instead of the WiFi status --
         * the user always sees what state the radio is in. */
        if (mode_sm_active()) {
            char ms[192]; mode_sm_status(ms, sizeof(ms));
            snprintf(st, sizeof(st), "%s", ms);
        }
        static char last_net_st[192] = "";
        if (strcmp(last_net_st, st) != 0) {
            snprintf(last_net_st, sizeof(last_net_st), "%s", st);
            lv_label_set_text(g_net_status, st);
        }
        /* v2.0.1: grey/ungrey the scan/restart/connect buttons. */
        net_sync_switch_ui();
        return;
    }
    /* 壁纸界面：下载状态 + 预览/应用
     * v2.14: 网络自动更新计时已不在这个分支里 -- 它现在跑在上面每 tick
     * 都执行的公共段（见 wx_auto_due() 后的 v2.14 块），否则只有在壁纸
     * 页时才会触发（v2.13 的 bug，板 2026-12-06）。 */
    if (lv_scr_act() == scr_wp) {
        /* v2.0.3: the status label is written ONLY when its text changes.
         * The old code called lv_label_set_text(g_wp_status, ms) on
         * EVERY 200ms tick while switching / in AP mode / failure
         * pending -- and lv_label_set_text invalidates unconditionally
         * (lvgl/src/widgets/lv_label.c:90), so the 760px label redrew
         * forever (host-measured: 1,747,896 px / 10s idle, 50/50 ticks
         * nonzero, max window 180,876 px). That is the "wallpaper list
         * looks force-refreshed all the time" (board 2026-12-01 00:18,
         * symptom B) and a main-thread load that starves the 30ms indev
         * reads on the slow board CPU (contributor to symptom A). The
         * wallpaper LIST itself was never rebuilt per tick (build_wp
         * fills it once; only a scan/selection/apply touches it) -- the
         * perceived refresh was the status label right above it. */
        wp_sync_switch_ui();
        /* v2.13: refresh the IP hint line on the same tick (it reads the
         * live wlan0 address, so it follows connect/disconnect and
         * AP<->STA switches without entering the screen again). */
        wp_ip_label_refresh();
        if (mode_sm_active() || g_ap_on || mode_sm_has_fail()) {
            char ms[192]; mode_sm_status(ms, sizeof(ms));
            /* v2.1: in web-upload (AP) mode, append the manual URL with
             * the LIVE wlan0 AP address (read, never hardcoded).
             * Keep :8080 -- the upload server listens on 8080 and the
             * bare IP only works via the captive-portal redirect, which
             * is unreliable. */
            if (g_ap_on) {
                char ip[64];
                if (wp_ap_url(ip, sizeof(ip))) {
                    char ms2[320];
                    snprintf(ms2, sizeof(ms2), "%s 手动连接：http://%s:8080", ms, ip);
                    wp_set_status_guarded(ms2);
                } else wp_set_status_guarded(ms);
            } else wp_set_status_guarded(ms);
        }
        pthread_mutex_lock(&g_lock);
        char dl[256]; snprintf(dl, sizeof(dl), "%s", g_dl_status);
        int busy = g_worker_busy;
        pthread_mutex_unlock(&g_lock);
        if (dl[0] && !busy && !mode_sm_active() && !g_ap_on && !mode_sm_has_fail()) {
            wp_set_status_guarded(dl);
            pthread_mutex_lock(&g_lock); g_dl_status[0] = 0; pthread_mutex_unlock(&g_lock);
        }
        /* v2.3: the worker handoff (g_pending_wallpaper /
         * g_pending_preview) now runs on EVERY tick above, not only
         * on scr_wp -- a download finishing on another screen used
         * to wait until the user happened to visit the wallpaper
         * screen. */
        return;
    }
    /* 时间设置界面：NTP 状态 */
    if (lv_scr_act() == scr_clock) {
        pthread_mutex_lock(&g_lock);
        char ntp[128]; snprintf(ntp, sizeof(ntp), "%s", g_ntp_status);
        pthread_mutex_unlock(&g_lock);
        /* v2.0.3: same unconditional-invalidate guard as the time/date
         * labels above -- the NTP string is rewritten by the boot SM
         * only when it changes, but this tick runs 5x/second. */
        static char last_ntp[128] = "";
        if (ntp[0] && strcmp(last_ntp, ntp) != 0) {
            snprintf(last_ntp, sizeof(last_ntp), "%s", ntp);
            lv_label_set_text(g_ntp_label, ntp);
            /* v2.2 (item 1b): an NTP sync just completed while this
             * screen is shown -- the system time jumped, so refresh
             * the calendar + rollers + year label from the live
             * system time. The "正在同步 ..." line the thread writes
             * first guarantees a repeated success is still a change
             * (so a second sync refreshes again). A failed sync does
             * not move the clock, so no refresh. */
            if (strncmp(ntp, "NTP 同步成功", strlen("NTP 同步成功")) == 0)
                clock_refresh_from_system();
        }
        return;
    }
    /* 天气界面：状态行（ui_weather_poll_tick 是 guarded writer，只在
     * 文本变化时写）。进入时的刷新由上面的 screen-entry 检测触发，
     * 30 分钟自动刷新由上面的 wx_auto_due() 触发。 */
    if (lv_scr_act() == scr_wx) {
        ui_weather_poll_tick();
        return;
    }
}
