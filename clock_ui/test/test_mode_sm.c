/* Host test for v2.0.4 mode switch -- proves, with the real LVGL 8.3 and
 * the real mode_sm.c + wifi.c (shell / probe / file / clock / saved-ssid
 * / UDP all injected with fakes), everything v2.0.3 proved, plus the
 * v2.0.4 additions:
 *   - SOFT switch: AP->station and station->AP complete with NO rmmod /
 *     insmod recorded at all (the board 2026-12-01 01:57 rmmod 8s
 *     unload timeout is gone from the main path); the soft commands
 *     (down + flush + up) ran, and the log says "mode: type now
 *     <managed/AP>";
 *   - `iw set type` fallback: when the daemon leaves the wrong type
 *     (wpa leaves AP / hostapd leaves managed), one corrective round
 *     runs and the switch still completes, still with no rmmod;
 *   - fallback reload: a soft-switch failure falls back to the v2.0.3
 *     driver reload exactly ONCE (log + exactly one rmmod r8723bs);
 *     a second soft failure after the reload fails the switch with a
 *     named verdict and NO second reload;
 *   - scan / restart-module: soft reset first, no rmmod on success;
 *     soft failure -> one reload fallback, then the scan / restart
 *     completes.
 * The v2.0.3 coverage is kept, reworked where the soft path changed
 * the trigger: the rmmod-stuck / rmmod-failed / insmod-failed
 * scenarios now force the fallback first (wlan0 missing at soft
 * switch), and the per-state watchdog test now targets the SOFT 10s
 * budget (the RESET 40s budget is a backstop only -- the unload
 * itself fails at its 8s/5s deadlines first).
 * No fbdev/evdev/board needed: dummy display + fake pointer indev.
 * Build: gcc -O1 -g -I. -Isrc test/test_mode_sm.c [all src .c except
 *        main.c] [all lvgl .c] lv_drivers/indev/evdev.c
 *        lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm
 * Exit 0 = all checks pass. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "common.h"
#include "wifi.h"
#include "mode_sm.h"

static int failures = 0;
#define CHECK(cond, msg) do { \
    if (cond) printf("PASS: %s\n", msg); \
    else { printf("FAIL: %s\n", msg); failures++; } \
} while (0)

static lv_color_t buf1[800 * 100];
static void dummy_flush(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *color_p)
{
    (void)drv; (void)area; (void)color_p;
    lv_disp_flush_ready(drv);
}
static lv_point_t stage_pt = {0, 0};
static lv_indev_state_t stage_state = LV_INDEV_STATE_REL;
static void fake_read(lv_indev_drv_t *drv, lv_indev_data_t *data)
{
    (void)drv;
    data->point = stage_pt;
    data->state = stage_state;
}
static void pump(int n)
{
    for (int i = 0; i < n; i++) { lv_tick_inc(5); lv_timer_handler(); usleep(1000); }
}
static void tap(int x, int y)
{
    stage_pt.x = x; stage_pt.y = y;
    stage_state = LV_INDEV_STATE_PR; pump(10);
    stage_state = LV_INDEV_STATE_REL; pump(10);
}

/* ---- fake board ---- */
static int fake_wlan0 = 1, fake_mod = 1, fake_ap = 0;
static const char *fake_wpa_state = "";
static int fake_has_ip = 0;
static int probe_calls = 0;
static int complete_after = -1;   /* probe calls until COMPLETED, -1 = never */
static int fail_insmod = 0;
static int no_saved_ssid = 0;
static long fake_now = 0;
static char cmdlog[8192];
static int cmdlog_len = 0;
/* v2.0.2: fake daemon processes, so the per-sub-step alive checks in
 * MS_AP_SERVICES can be exercised (start sets the flag, killall
 * clears it, pidof reports it). */
static int fake_proc_dhcp = 0, fake_proc_captive = 0, fake_proc_www = 0;
static int fake_captive_installed = 1;
static int fake_fail_www = 0;   /* wallpaper_server start never comes alive */
/* v2.0.3: fake driver-blocking processes for the STOP_OLD verify
 * (wpa_supplicant / hostapd / udhcpc / iw), a fake rmmod process, and
 * the UDP-67 listening state for the DHCP step. */
static int fake_proc_wpa = 0, fake_proc_hostapd = 0, fake_proc_udhcpc = 0, fake_proc_iw = 0;
static int fake_stuck_wpa = 0, fake_stuck_hostapd = 0, fake_stuck_udhcpc = 0, fake_stuck_iw = 0;
static int fake_rmmod_running = 0;   /* a rmmod process is alive (stuck in D state) */
static int fake_rmmod_stuck = 0;     /* rmmod never unloads the module */
static int fake_udp67 = 0;           /* something listens on UDP 67 */
static int fake_dhcp_deaf = 0;       /* dhcp_server starts but never listens on UDP 67 */
/* v2.0.4: the daemon leaves the interface in the WRONG type (it
 * started but never set the mode): wpa_supplicant -B leaves AP,
 * hostapd -B leaves managed. The `iw set type` corrective round must
 * then fix it. fake_settype_fails makes even `iw set type` fail, so
 * the second soft failure is reachable (fallback already used). */
static int fake_wpa_leaves_ap = 0;
static int fake_hostapd_leaves_managed = 0;
static int fake_settype_fails = 0;
static int fake_udp(int port) { return (port == 67) ? fake_udp67 : 0; }
/* v2.0.3: UDP-67 socket owner for the owner check (board 2026-12-01
 * 00:58: port held, no dhcp_server process). fake_dhcp_pid is the pid
 * a fresh dhcp_server gets; a stale holder has another pid/comm. */
static int fake_dhcp_pid = 1234;
static int fake_udp67_owner = 0;
static char fake_udp67_comm[64] = "";
static int fake_stuck_holder = 0;    /* the holder survives kill (D state) */
static int fake_udp_owner(int port, char *comm, size_t n)
{
    if (port != 67 || !fake_udp67) { if (comm && n) comm[0] = 0; return 0; }
    if (comm && n) snprintf(comm, n, "%s", fake_udp67_comm);
    return fake_udp67_owner;
}

static void cmd_count(const char *sub, int *out)
{
    int n = 0; const char *p = cmdlog;
    while ((p = strstr(p, sub)) != NULL) { n++; p += strlen(sub); }
    *out = n;
}

static int fake_shell(const char *cmd)
{
    int l = (int)strlen(cmd);
    if (cmdlog_len + l + 2 < (int)sizeof(cmdlog)) {
        memcpy(cmdlog + cmdlog_len, cmd, l); cmdlog_len += l;
        cmdlog[cmdlog_len++] = '\n'; cmdlog[cmdlog_len] = 0;
    }
    /* v2.0.3: killall clears the named fake processes, unless that
     * process is marked stuck (a D-state process survives kill -9).
     * A killall dhcp_server only frees UDP 67 if OUR server held it --
     * a foreign stale holder keeps the port. */
    if (strstr(cmd, "killall")) {
        if (strstr(cmd, "wpa_supplicant") && !fake_stuck_wpa) fake_proc_wpa = 0;
        if (strstr(cmd, "hostapd") && !fake_stuck_hostapd) fake_proc_hostapd = 0;
        if (strstr(cmd, "udhcpc") && !fake_stuck_udhcpc) fake_proc_udhcpc = 0;
        if (strstr(cmd, "dhcp_server")) {
            fake_proc_dhcp = 0;
            if (fake_udp67_owner == fake_dhcp_pid) { fake_udp67 = 0; fake_udp67_owner = 0; fake_udp67_comm[0] = 0; }
        }
        if (strstr(cmd, "wallpaper_server")) fake_proc_www = 0;
        if (strstr(cmd, "captive_portal")) fake_proc_captive = 0;
        if (strstr(cmd, "iw") && !fake_stuck_iw) fake_proc_iw = 0;
        return 0;
    }
    /* v2.0.3: single-pid kill (the stale UDP-67 holder). */
    if (strncmp(cmd, "kill ", 5) == 0) {
        int pid = 0;
        if (sscanf(cmd + 5, "%d", &pid) == 1) {
            if (pid == fake_udp67_owner && !fake_stuck_holder) {
                fake_udp67 = 0; fake_udp67_owner = 0; fake_udp67_comm[0] = 0;
            }
            if (pid == fake_dhcp_pid) fake_proc_dhcp = 0;
        }
        return 0;
    }
    /* v2.0.4: `iw set type` -- the corrective round. These MUST come
     * before the "type managed" / "type AP" query handlers below:
     * "set type managed" contains "type managed". A failing set
     * changes nothing (the re-verify then fails). */
    if (strstr(cmd, "set type __ap")) { if (!fake_settype_fails) fake_ap = 1; return fake_settype_fails ? 1 : 0; }
    if (strstr(cmd, "set type managed")) { if (!fake_settype_fails) fake_ap = 0; return fake_settype_fails ? 1 : 0; }
    if (strstr(cmd, "type managed")) return fake_ap ? 1 : 0;
    if (strstr(cmd, "type AP")) return fake_ap ? 0 : 1;
    /* v2.0.4: the canned scan result -- the fake `iw scan` writes the
     * file the real scan_thread then parses (2 SSIDs). */
    if (strstr(cmd, "iw dev wlan0 scan")) {
        FILE *sf = fopen("/tmp/wifi_scan.txt", "w");
        if (sf) {
            fputs("BSS 00:11:22:33:44:55(on wlan0)\n\tSSID: iPhone 13\n"
                  "BSS 66:77:88:99:aa:bb(on wlan0)\n\tSSID: ChinaNet-b66b\n", sf);
            fclose(sf);
        }
        return 0;
    }
    /* pidof checks MUST come before the bare "udhcpc" handler below:
     * "pidof udhcpc" contains "udhcpc", and the start handler would
     * otherwise set the flag and report the process alive. */
    if (strstr(cmd, "pidof dhcp_server")) return fake_proc_dhcp ? 0 : 1;
    if (strstr(cmd, "pidof captive_portal")) return fake_proc_captive ? 0 : 1;
    if (strstr(cmd, "pidof wallpaper_server")) return fake_proc_www ? 0 : 1;
    if (strstr(cmd, "pidof wpa_supplicant")) return fake_proc_wpa ? 0 : 1;
    if (strstr(cmd, "pidof hostapd")) return fake_proc_hostapd ? 0 : 1;
    if (strstr(cmd, "pidof udhcpc")) return fake_proc_udhcpc ? 0 : 1;
    if (strstr(cmd, "pidof iw")) return fake_proc_iw ? 0 : 1;
    if (strstr(cmd, "pidof rmmod")) return fake_rmmod_running ? 0 : 1;
    /* v2.0.4: the daemon sets the interface mode itself on start
     * (Grok reference) -- hostapd -> AP, wpa_supplicant -> managed --
     * unless the fake flag says it left the wrong type. */
    if (strstr(cmd, "hostapd -B")) { if (!fake_hostapd_leaves_managed) fake_ap = 1; fake_proc_hostapd = 1; return 0; }
    if (strstr(cmd, "wpa_supplicant -B")) {
        if (!fake_wpa_leaves_ap) fake_ap = 0;
        fake_wpa_state = "ASSOCIATING"; fake_has_ip = 0; probe_calls = 0; fake_proc_wpa = 1; return 0;
    }
    if (strstr(cmd, "udhcpc")) { if (!strcmp(fake_wpa_state, "COMPLETED")) fake_has_ip = 1; fake_proc_udhcpc = 1; return 0; }
    if (strstr(cmd, "insmod")) { if (!fail_insmod) { fake_wlan0 = 1; fake_mod = 1; } return 0; }
    if (strstr(cmd, "rmmod")) { if (!fake_rmmod_stuck) { fake_wlan0 = 0; fake_mod = 0; fake_ap = 0; fake_wpa_state = ""; fake_has_ip = 0; } return 0; }
    /* v2.0.2: daemon starts for MS_AP_SERVICES */
    if (strstr(cmd, "dhcp_server &")) {
        /* v2.0.3: a held port makes the new server fail bind and exit
         * at once (board 2026-12-01 00:58); otherwise it starts, and
         * unless deaf it listens as our dhcp_server. */
        if (fake_udp67 && fake_udp67_owner != 0 && fake_udp67_owner != fake_dhcp_pid) {
            fake_proc_dhcp = 0;   /* bind failed, exited at once */
        } else {
            fake_proc_dhcp = 1;
            if (!fake_dhcp_deaf) {
                fake_udp67 = 1; fake_udp67_owner = fake_dhcp_pid;
                snprintf(fake_udp67_comm, sizeof(fake_udp67_comm), "%s", "dhcp_server");
            }
        }
        return 0;
    }
    if (strstr(cmd, "captive_portal &")) { fake_proc_captive = 1; return 0; }
    if (strstr(cmd, "wallpaper_server --root")) { if (!fake_fail_www) fake_proc_www = 1; return 0; }
    return 0;
}

static int fake_probe(char *state, size_t nstate, char *ssid, size_t nssid, int *has_ip)
{
    probe_calls++;
    if (complete_after >= 0 && probe_calls >= complete_after) {
        fake_wpa_state = "COMPLETED";
        fake_has_ip = 1;
    }
    if (state && nstate) snprintf(state, nstate, "%s", fake_wpa_state);
    if (ssid && nssid) snprintf(ssid, nssid, "%s", "iPhone 13");
    if (has_ip) *has_ip = fake_has_ip;
    return strcmp(fake_wpa_state, "COMPLETED") == 0;
}

static int fake_file(const char *p)
{
    if (!strcmp(p, "/sys/class/net/wlan0")) return fake_wlan0;
    if (!strcmp(p, "/sys/module/r8723bs") || !strcmp(p, "/sys/module/cfg80211")) return fake_mod;
    if (!strcmp(p, "/usr/sbin/captive_portal") || !strcmp(p, "/usr/bin/captive_portal")) return fake_captive_installed;
    return 0;
}

static long fake_now_fn(void) { return fake_now; }

static int fake_saved_ssid(char *out, size_t n)
{
    if (no_saved_ssid) return 0;
    snprintf(out, n, "%s", "iPhone 13");
    return 1;
}

/* one SM tick with the fake clock advancing 200ms (the ui_poll period) */
static void tick(void) { mode_sm_tick(); fake_now += 200; }

/* drive the SM until idle (or max_ticks); returns ticks used */
static int drive(int max_ticks)
{
    int t = 0;
    while (mode_sm_active() && t < max_ticks) { tick(); t++; }
    return t;
}

static void reset_fake(void)
{
    fake_wlan0 = 1; fake_mod = 1; fake_ap = 0;
    fake_wpa_state = ""; fake_has_ip = 0;
    probe_calls = 0; complete_after = -1;
    fail_insmod = 0; no_saved_ssid = 0;
    fake_now = 0;
    fake_proc_dhcp = 0; fake_proc_captive = 0; fake_proc_www = 0;
    fake_captive_installed = 1; fake_fail_www = 0;
    fake_proc_wpa = 0; fake_proc_hostapd = 0; fake_proc_udhcpc = 0; fake_proc_iw = 0;
    fake_stuck_wpa = 0; fake_stuck_hostapd = 0; fake_stuck_udhcpc = 0; fake_stuck_iw = 0;
    fake_rmmod_running = 0; fake_rmmod_stuck = 0;
    fake_udp67 = 0; fake_dhcp_deaf = 0;
    fake_wpa_leaves_ap = 0; fake_hostapd_leaves_managed = 0; fake_settype_fails = 0;
    fake_udp67_owner = 0; fake_udp67_comm[0] = 0; fake_stuck_holder = 0;
    cmdlog_len = 0; cmdlog[0] = 0;
    pthread_mutex_lock(&g_lock);
    g_ap_on = 0; g_wifi_ok = 0; g_worker_busy = 0; g_worker_busy_since_ms = 0;
    g_log[0] = 0;   /* v2.0.2: per-test log assertions need a clean log */
    snprintf(g_wifi_ssid, sizeof(g_wifi_ssid), "%s", "");
    snprintf(g_wifi_status, sizeof(g_wifi_status), "%s", "");
    pthread_mutex_unlock(&g_lock);
}

static void mode_status(char *b, size_t n) { mode_sm_status(b, n); }

/* find a direct child of par whose top-left corner is (x, y) */
static lv_obj_t *child_at(lv_obj_t *par, int x, int y)
{
    for (uint32_t k = 0; k < lv_obj_get_child_cnt(par); k++) {
        lv_obj_t *c = lv_obj_get_child(par, k);
        lv_area_t ar; lv_obj_get_coords(c, &ar);
        if (ar.x1 == x && ar.y1 == y) return c;
    }
    return NULL;
}

int main(void)
{
    lv_init();
    static lv_disp_draw_buf_t draw_buf;
    lv_disp_draw_buf_init(&draw_buf, buf1, NULL, 800 * 100);
    static lv_disp_drv_t disp_drv;
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = 800; disp_drv.ver_res = 480;
    disp_drv.flush_cb = dummy_flush; disp_drv.draw_buf = &draw_buf;
    lv_disp_drv_register(&disp_drv);
    static lv_indev_drv_t indev_drv;
    lv_indev_drv_init(&indev_drv);
    indev_drv.type = LV_INDEV_TYPE_POINTER;
    indev_drv.read_cb = fake_read;
    lv_indev_drv_register(&indev_drv);

    mode_sm_set_shell(fake_shell);
    mode_sm_set_probe(fake_probe);
    mode_sm_set_filecheck(fake_file);
    mode_sm_set_now(fake_now_fn);
    mode_sm_set_saved_ssid(fake_saved_ssid);
    mode_sm_set_udp(fake_udp);   /* v2.0.3: UDP-67 listening check is fake too */
    mode_sm_set_udp_owner(fake_udp_owner);   /* v2.0.3: UDP-67 owner check is fake too */
    wifi_set_shell(fake_shell);       /* v2.0.4: scan/restart soft paths use the same fake */
    wifi_set_filecheck(fake_file);

    build_wp();
    build_net();
    lv_scr_load(scr_wp);
    pump(10);

    char ms[192];
    int n_rmmod, n_insmod, n_hostapd, n_dhcp, n_captive, n_www, n_wpa;

    /* --- 1. AP switch completes (client -> AP) --- */
    reset_fake();
    pthread_mutex_lock(&g_lock);
    g_wifi_ok = 1; snprintf(g_wifi_ssid, sizeof(g_wifi_ssid), "%s", "iPhone 13");
    pthread_mutex_unlock(&g_lock);
    CHECK(mode_sm_start_ap() == 1, "1: start AP switch accepted");
    drive(200);
    CHECK(!mode_sm_active(), "1: AP switch finishes (not stuck)");
    CHECK(mode_sm_is_ap(), "1: ends in AP mode");
    CHECK(!g_worker_busy, "1: busy cleared after AP switch");
    mode_status(ms, sizeof(ms));
    CHECK(strstr(ms, "网页上传热点") != NULL, "1: status shows AP mode");
    cmd_count("rmmod r8723bs", &n_rmmod);
    { int n_rmmod_cfg = 0; cmd_count("rmmod cfg80211", &n_rmmod_cfg);
      CHECK(n_rmmod == 0 && n_rmmod_cfg == 0, "1: v2.0.4 soft switch -- NO rmmod/insmod on the main path"); }
    cmd_count("hostapd -B", &n_hostapd); cmd_count("dhcp_server", &n_dhcp);
    cmd_count("captive_portal", &n_captive); cmd_count("wallpaper_server", &n_www);
    CHECK(n_hostapd == 1 && n_dhcp >= 1 && n_captive >= 1 && n_www >= 1,
          "1: hostapd + dhcp + captive portal + wallpaper server all started");
    CHECK(strstr(g_log, "mode: type now AP") != NULL, "1: log says mode: type now AP (hostapd set it)");
    CHECK(strstr(g_log, "mode: soft switch: interface up, driver still loaded") != NULL,
          "1: log says soft switch done, driver still loaded");
    { int n_bcast = 0; cmd_count("broadcast 192.168.10.255", &n_bcast);
      CHECK(n_bcast >= 1, "1: AP address set with explicit broadcast 192.168.10.255 (Grok 2026-12-01)"); }
    CHECK(g_wifi_ok == 0, "1: client link flag cleared in AP mode");

    /* --- 2. buttons greyed during a switch; tap cannot double-start;
     *       scan/restart show "正在切换，请稍候"; poll refreshes label --- */
    reset_fake();
    pthread_mutex_lock(&g_lock);
    g_wifi_ok = 1; snprintf(g_wifi_ssid, sizeof(g_wifi_ssid), "%s", "iPhone 13");
    pthread_mutex_unlock(&g_lock);
    CHECK(mode_sm_start_ap() == 1, "2: start 2nd AP switch accepted");
    wp_sync_switch_ui(); net_sync_switch_ui();
    lv_obj_t *ap_btn = child_at(scr_wp, 360, 120);
    lv_obj_t *scan_btn = child_at(scr_net, 20, 100);
    lv_obj_t *rst_btn = child_at(scr_net, 200, 100);
    CHECK(ap_btn && lv_obj_has_state(ap_btn, LV_STATE_DISABLED), "2: 网页上传 button DISABLED while switching");
    CHECK(scan_btn && lv_obj_has_state(scan_btn, LV_STATE_DISABLED), "2: 扫描热点 button DISABLED while switching");
    CHECK(rst_btn && lv_obj_has_state(rst_btn, LV_STATE_DISABLED), "2: 重启网络模块 button DISABLED while switching");
    cmd_count("hostapd -B", &n_hostapd);
    tap(470, 144);   /* tap 网页上传 (360,120,220x48) mid-switch */
    cmd_count("hostapd -B", &n_wpa);
    CHECK(n_wpa == n_hostapd, "2: tapping 网页上传 mid-switch starts no second switch");
    CHECK(mode_sm_active(), "2: switch still running after the tap");
    scan_btn_cb(NULL);
    CHECK(strcmp(g_wifi_status, "正在切换，请稍候") == 0, "2: scan during switch says 正在切换，请稍候");
    restart_wifi_btn_cb(NULL);
    CHECK(strcmp(g_wifi_status, "正在切换，请稍候") == 0, "2: restart during switch says 正在切换，请稍候");
    /* poll refreshes the wallpaper label from the live mode string */
    lv_scr_load(scr_wp); pump(5);
    ui_poll_cb(NULL); ui_poll_cb(NULL);
    CHECK(strstr(lv_label_get_text(g_wp_status), "正在切换") != NULL,
          "2: ui_poll rewrites wp status label from live mode string");
    drive(200);
    CHECK(!mode_sm_active() && mode_sm_is_ap(), "2: switch completes to AP mode");
    wp_sync_switch_ui(); net_sync_switch_ui();
    CHECK(ap_btn && !lv_obj_has_state(ap_btn, LV_STATE_DISABLED), "2: buttons re-enabled after switch");
    /* steady AP mode: scan/restart refuse with a reason, not silence */
    scan_btn_cb(NULL);
    CHECK(strstr(g_wifi_status, "网页上传热点模式") != NULL, "2: scan in AP mode explains to exit upload first");

    /* --- 3. client switch completes (AP -> client) --- */
    reset_fake();
    fake_ap = 1;
    complete_after = 5;   /* association completes after 5 probe calls */
    pthread_mutex_lock(&g_lock); g_ap_on = 1; pthread_mutex_unlock(&g_lock);
    CHECK(mode_sm_start_client() == 1, "3: start client switch accepted");
    drive(200);
    CHECK(!mode_sm_active(), "3: client switch finishes");
    CHECK(!mode_sm_is_ap() && g_wifi_ok == 1, "3: back in client mode, connected");
    CHECK(!g_worker_busy, "3: busy cleared after client switch");
    mode_status(ms, sizeof(ms));
    CHECK(strstr(ms, "已连接 iPhone 13") != NULL, "3: status shows 已连接 iPhone 13");
    cmd_count("rmmod r8723bs", &n_rmmod);
    { int n_rmmod_cfg = 0; cmd_count("rmmod cfg80211", &n_rmmod_cfg);
      CHECK(n_rmmod == 0 && n_rmmod_cfg == 0, "3: v2.0.4 soft switch back -- NO rmmod/insmod either way"); }
    cmd_count("wpa_supplicant -B", &n_wpa);
    CHECK(strstr(g_log, "mode: type now managed") != NULL, "3: log says mode: type now managed (wpa set it)");
    CHECK(n_wpa == 1, "3: wpa_supplicant started once");

    /* --- 4. client switch timeout: never associates -> defined state,
     *       busy cleared, scan works again afterwards --- */
    reset_fake();
    fake_ap = 1; complete_after = -1;   /* never completes */
    pthread_mutex_lock(&g_lock); g_ap_on = 1; pthread_mutex_unlock(&g_lock);
    CHECK(mode_sm_start_client() == 1, "4: start client switch (will time out)");
    int used = drive(300);   /* 300 ticks x 200ms = 60s fake time, deadline is 20s */
    CHECK(!mode_sm_active(), "4: timed-out switch finishes (not stuck)");
    CHECK(used < 300, "4: switch aborted at its deadline, did not run to max ticks");
    CHECK(!mode_sm_is_ap() && g_wifi_ok == 0, "4: defined abort state (AP off, client unconnected)");
    CHECK(!g_worker_busy, "4: busy cleared after failed switch");
    mode_status(ms, sizeof(ms));
    CHECK(strstr(ms, "切换失败") != NULL && strstr(ms, "超时") != NULL,
          "4: status shows 切换失败…超时…");
    /* scan works again after the failed switch (the v2.0 wedge) */
    CHECK(!mode_sm_active() && !g_worker_busy, "4: preconditions for scan hold after failure");
    scan_btn_cb(NULL);
    CHECK(g_worker_busy == 1, "4: scan button starts a scan after failed switch");
    { int waited = 0; while (g_worker_busy && waited < 40) { sleep(1); waited++; } }
    CHECK(!g_worker_busy, "4: scan thread finished (host: fake soft reset + canned scan)");

    /* --- 5. driver load failure: wlan0 never appears. v2.0.4: the AP
     *       switch no longer insmods on the main path, so this now
     *       triggers as soft-switch failure (wlan0 missing) -> ONE
     *       reload fallback -> insmod fails -> named verdict --- */
    reset_fake();
    fake_wlan0 = 0;   /* no interface: the soft switch cannot work */
    fail_insmod = 1;
    pthread_mutex_lock(&g_lock);
    g_wifi_ok = 1; snprintf(g_wifi_ssid, sizeof(g_wifi_ssid), "%s", "iPhone 13");
    pthread_mutex_unlock(&g_lock);
    CHECK(mode_sm_start_ap() == 1, "5: start AP switch (wlan0 missing, insmod will fail)");
    drive(200);
    CHECK(!mode_sm_active(), "5: failed switch finishes");
    CHECK(!mode_sm_is_ap() && !g_worker_busy, "5: not in AP mode, busy cleared");
    mode_status(ms, sizeof(ms));
    CHECK(strstr(ms, "切换失败") != NULL, "5: status shows 切换失败");
    CHECK(strstr(ms, "驱动加载失败") != NULL, "5: status names the insmod failure (驱动加载失败，wlan0 未出现)");
    CHECK(strstr(g_log, "mode: soft switch failed (wlan0 未出现（软切换）), falling back to driver reload") != NULL,
          "5: log says the soft switch failed and fell back to the reload");
    cmd_count("rmmod r8723bs", &n_rmmod);
    CHECK(n_rmmod == 1, "5: the fallback reload ran exactly once");
    fail_insmod = 0;

    /* --- 6. per-state watchdog (v2.0.2): v2.0.4 targets the SOFT 10s
     *       budget -- the RESET 40s budget is a backstop only (the
     *       unload itself fails at its 8s/5s deadlines first) --- */
    reset_fake();
    pthread_mutex_lock(&g_lock);
    g_wifi_ok = 1; snprintf(g_wifi_ssid, sizeof(g_wifi_ssid), "%s", "iPhone 13");
    pthread_mutex_unlock(&g_lock);
    CHECK(mode_sm_start_ap() == 1, "6: start AP switch (clock will jump)");
    tick(); tick();   /* two ticks: STOP_OLD done, now inside MS_SOFT */
    CHECK(mode_sm_active(), "6: still switching after 2 ticks");
    fake_now += 11000;   /* jump past the 10s SOFT budget */
    tick();
    CHECK(!mode_sm_active(), "6: watchdog aborts the stalled switch");
    CHECK(!g_worker_busy, "6: busy cleared by watchdog abort");
    mode_status(ms, sizeof(ms));
    CHECK(strstr(ms, "切换失败") != NULL && strstr(ms, "超时") != NULL && strstr(ms, "软切换") != NULL,
          "6: status names the stuck step (切换失败…超时…软切换…10s)");

    /* --- 7. no saved SSID: client switch fails fast with a reason --- */
    reset_fake();
    fake_ap = 1; no_saved_ssid = 1;
    pthread_mutex_lock(&g_lock); g_ap_on = 1; pthread_mutex_unlock(&g_lock);
    CHECK(mode_sm_start_client() == 1, "7: start client switch (no saved SSID)");
    drive(200);
    CHECK(!mode_sm_active() && !g_worker_busy, "7: fails fast, busy cleared");
    mode_status(ms, sizeof(ms));
    CHECK(strstr(ms, "没有已保存的 WiFi") != NULL, "7: status says 没有已保存的 WiFi");

    /* --- 8. worker-busy watchdog --- */
    worker_busy_set(1);
    g_worker_busy_since_ms = now_ms() - 100000;   /* stuck 100s */
    worker_busy_watchdog();
    CHECK(!g_worker_busy, "8: watchdog force-clears a >90s stuck busy");
    worker_busy_set(1);   /* fresh busy must survive */
    worker_busy_watchdog();
    CHECK(g_worker_busy == 1, "8: watchdog leaves a fresh busy alone");
    worker_busy_set(0);

    /* --- 9. v2.0.2: captive_portal not installed -> switch still succeeds --- */
    reset_fake();
    fake_captive_installed = 0;
    pthread_mutex_lock(&g_lock);
    g_wifi_ok = 1; snprintf(g_wifi_ssid, sizeof(g_wifi_ssid), "%s", "iPhone 13");
    pthread_mutex_unlock(&g_lock);
    CHECK(mode_sm_start_ap() == 1, "9: start AP switch (no captive_portal)");
    drive(200);
    CHECK(!mode_sm_active() && mode_sm_is_ap(), "9: AP switch succeeds without captive_portal");
    CHECK(!g_worker_busy, "9: busy cleared");
    CHECK(strstr(g_log, "mode: captive_portal 未安装，跳过") != NULL, "9: log says captive_portal skipped");
    CHECK(strstr(g_log, "mode: dhcp_server attempt 1 -> 0 alive=1 listening=1") != NULL, "9: dhcp sub-step logged with alive=1 listening=1");
    CHECK(strstr(g_log, "mode: wallpaper_server -> 0 alive=1") != NULL, "9: wallpaper_server sub-step logged with alive=1");

    /* --- 10. v2.0.2: wallpaper_server never comes alive -> verdict names
     *       it; failure shows on screen; exit-upload tap logs + dismisses --- */
    reset_fake();
    fake_fail_www = 1;
    pthread_mutex_lock(&g_lock);
    g_wifi_ok = 1; snprintf(g_wifi_ssid, sizeof(g_wifi_ssid), "%s", "iPhone 13");
    pthread_mutex_unlock(&g_lock);
    CHECK(mode_sm_start_ap() == 1, "10: start AP switch (wallpaper_server will fail)");
    drive(200);
    CHECK(!mode_sm_active() && !mode_sm_is_ap(), "10: failed switch finishes, not in AP mode");
    CHECK(!g_worker_busy, "10: busy cleared after failed switch");
    CHECK(mode_sm_has_fail(), "10: failure is pending");
    mode_status(ms, sizeof(ms));
    CHECK(strstr(ms, "上传服务未起来") != NULL, "10: status names wallpaper_server failure");
    CHECK(strstr(g_log, "mode: wallpaper_server -> 0 alive=0") != NULL, "10: wallpaper_server sub-step logged alive=0");
    /* the failure text reaches the wallpaper screen label (v2.0.1 bug:
     * it stayed on the old step text "正在切换到网页上传：启动上传服务…") */
    lv_scr_load(scr_wp); pump(5);
    ui_poll_cb(NULL); ui_poll_cb(NULL);
    CHECK(strstr(lv_label_get_text(g_wp_status), "上传服务未起来") != NULL,
          "10: ui_poll shows the failure text on the wp screen");
    /* the enter button reads 网页上传 again (client mode) */
    wp_sync_switch_ui();
    lv_obj_t *ap_btn10 = child_at(scr_wp, 360, 120);
    lv_obj_t *ap_lab10 = ap_btn10 ? lv_obj_get_child(ap_btn10, 0) : NULL;
    CHECK(ap_lab10 && strcmp(lv_label_get_text(ap_lab10), "网页上传（开热点）") == 0,
          "10: enter button reads 网页上传 again after failed switch");
    /* tapping 退出上传 in client mode logs the refusal and dismisses the notice */
    wp_ap_exit_btn_cb(NULL);
    CHECK(!mode_sm_has_fail(), "10: exit-upload tap dismisses the failure notice");
    CHECK(strstr(g_log, "mode: exit-upload ignored, not in AP mode") != NULL,
          "10: exit-upload refusal is logged with a reason");
    CHECK(strcmp(lv_label_get_text(g_wp_status), "已在 WiFi 客户端模式") == 0,
          "10: exit-upload tap shows 已在 WiFi 客户端模式");
    fake_fail_www = 0;

    /* --- 11. v2.0.2: watchdog verdict names the stuck state (STOP_OLD) --- */
    reset_fake();
    pthread_mutex_lock(&g_lock);
    g_wifi_ok = 1; snprintf(g_wifi_ssid, sizeof(g_wifi_ssid), "%s", "iPhone 13");
    pthread_mutex_unlock(&g_lock);
    CHECK(mode_sm_start_ap() == 1, "11: start AP switch (clock will jump in STOP_OLD)");
    fake_now += 9000;   /* past the 8s STOP_OLD budget before the first tick */
    tick();
    CHECK(!mode_sm_active(), "11: watchdog aborts in STOP_OLD");
    mode_status(ms, sizeof(ms));
    CHECK(strstr(ms, "卡在 停止旧服务") != NULL, "11: verdict names the stuck step (卡在 停止旧服务)");
    CHECK(!g_worker_busy, "11: busy cleared by watchdog abort");

    /* --- 12. v2.0.3: dhcp_server alive but NOT listening on UDP 67 ->
     *       one retry, then the verdict names DHCP (two phones got
     *       APIPA on v2.0.2, so this is the top-priority fix) --- */
    reset_fake();
    fake_dhcp_deaf = 1;   /* start never makes it listen */
    pthread_mutex_lock(&g_lock);
    g_wifi_ok = 1; snprintf(g_wifi_ssid, sizeof(g_wifi_ssid), "%s", "iPhone 13");
    pthread_mutex_unlock(&g_lock);
    CHECK(mode_sm_start_ap() == 1, "12: start AP switch (dhcp_server will be deaf)");
    drive(200);
    CHECK(!mode_sm_active() && !mode_sm_is_ap(), "12: deaf-DHCP switch finishes, not in AP mode");
    CHECK(!g_worker_busy, "12: busy cleared after DHCP failure");
    CHECK(mode_sm_has_fail(), "12: failure is pending");
    mode_status(ms, sizeof(ms));
    CHECK(strstr(ms, "DHCP 未起来") != NULL, "12: status names the DHCP failure");
    CHECK(strstr(g_log, "mode: dhcp_server attempt 2") != NULL, "12: dhcp_server was retried once");
    CHECK(strstr(g_log, "mode: dhcp_server attempt 1 -> 0 alive=1 listening=0") != NULL,
          "12: attempt 1 logged alive=1 listening=0 (alive alone is NOT enough)");
    fake_dhcp_deaf = 0;

    /* --- 13. v2.0.3: DHCP listening OK -> AP status shows "DHCP 运行中" --- */
    reset_fake();
    pthread_mutex_lock(&g_lock);
    g_wifi_ok = 1; snprintf(g_wifi_ssid, sizeof(g_wifi_ssid), "%s", "iPhone 13");
    pthread_mutex_unlock(&g_lock);
    CHECK(mode_sm_start_ap() == 1, "13: start AP switch (DHCP will listen)");
    drive(200);
    CHECK(!mode_sm_active() && mode_sm_is_ap(), "13: AP switch completes");
    mode_status(ms, sizeof(ms));
    CHECK(strstr(ms, "DHCP 运行中") != NULL, "13: AP status shows DHCP 运行中");

    /* --- 14. v2.0.3: rmmod stuck in D state (process alive, module still
     *       loaded) -> bounded fail "驱动卸载超时", no UI hang.
     *       v2.0.4: the soft path never rmmods, so this now triggers
     *       as soft-switch failure (wlan0 missing) -> fallback reload
     *       -> stuck unload --- */
    reset_fake();
    fake_wlan0 = 0;   /* force the soft switch to fail first */
    fake_rmmod_stuck = 1; fake_rmmod_running = 1;
    pthread_mutex_lock(&g_lock);
    g_wifi_ok = 1; snprintf(g_wifi_ssid, sizeof(g_wifi_ssid), "%s", "iPhone 13");
    pthread_mutex_unlock(&g_lock);
    CHECK(mode_sm_start_ap() == 1, "14: start AP switch (soft fails, rmmod will hang)");
    drive(200);   /* 8s deadline = 40 ticks; fails well inside 200 */
    CHECK(!mode_sm_active(), "14: stuck-rmmod switch finishes (does not hang forever)");
    CHECK(!g_worker_busy, "14: busy cleared after rmmod timeout");
    mode_status(ms, sizeof(ms));
    CHECK(strstr(ms, "驱动卸载超时") != NULL, "14: status says 驱动卸载超时");
    CHECK(strstr(g_log, "mode: rmmod r8723bs rc=") != NULL, "14: rmmod outcome logged with rc/still-loaded");
    CHECK(strstr(g_log, "falling back to driver reload") != NULL, "14: log says the fallback reload ran");
    fake_rmmod_stuck = 0; fake_rmmod_running = 0;

    /* --- 15. v2.0.3: rmmod exits but the module is still loaded ->
     *       one retry, then "驱动卸载失败". v2.0.4: same fallback
     *       trigger as 14 (wlan0 missing at soft switch) --- */
    reset_fake();
    fake_wlan0 = 0;   /* force the soft switch to fail first */
    fake_rmmod_stuck = 1; fake_rmmod_running = 0;   /* exits, module stays */
    pthread_mutex_lock(&g_lock);
    g_wifi_ok = 1; snprintf(g_wifi_ssid, sizeof(g_wifi_ssid), "%s", "iPhone 13");
    pthread_mutex_unlock(&g_lock);
    CHECK(mode_sm_start_ap() == 1, "15: start AP switch (soft fails, rmmod will fail silently)");
    drive(200);   /* 8s + retry 8s = ~80 ticks; inside 200 */
    CHECK(!mode_sm_active(), "15: failed-rmmod switch finishes");
    mode_status(ms, sizeof(ms));
    CHECK(strstr(ms, "驱动卸载失败") != NULL, "15: status says 驱动卸载失败 after one retry");
    CHECK(strstr(g_log, "falling back to driver reload") != NULL, "15: log says the fallback reload ran");
    fake_rmmod_stuck = 0;

    /* --- 16. v2.0.3: an iw scan that survives killall -9 blocks the
     *       switch with a named verdict, before any rmmod runs --- */
    reset_fake();
    fake_proc_iw = 1; fake_stuck_iw = 1;
    pthread_mutex_lock(&g_lock);
    g_wifi_ok = 1; snprintf(g_wifi_ssid, sizeof(g_wifi_ssid), "%s", "iPhone 13");
    pthread_mutex_unlock(&g_lock);
    CHECK(mode_sm_start_ap() == 1, "16: start AP switch (iw scan stuck)");
    drive(200);
    CHECK(!mode_sm_active(), "16: stuck-iw switch finishes");
    CHECK(!g_worker_busy, "16: busy cleared");
    mode_status(ms, sizeof(ms));
    CHECK(strstr(ms, "后台进程未退出") != NULL, "16: status says 后台进程未退出");
    CHECK(strstr(ms, "iw=1") != NULL, "16: verdict names the surviving process (iw=1)");
    { int n_rm; cmd_count("rmmod r8723bs", &n_rm); CHECK(n_rm == 0, "16: no rmmod ran while a blocker was alive"); }
    fake_proc_iw = 0; fake_stuck_iw = 0;

    /* --- 17. v2.0.3: an iw scan alive at switch start dies on the -9
     *       retry -> the switch proceeds and completes --- */
    reset_fake();
    fake_proc_iw = 1;   /* alive; the step-0 killall does not name iw */
    pthread_mutex_lock(&g_lock);
    g_wifi_ok = 1; snprintf(g_wifi_ssid, sizeof(g_wifi_ssid), "%s", "iPhone 13");
    pthread_mutex_unlock(&g_lock);
    CHECK(mode_sm_start_ap() == 1, "17: start AP switch (iw alive, not stuck)");
    drive(200);
    CHECK(!mode_sm_active() && mode_sm_is_ap(), "17: switch completes after the -9 retry kills iw");
    CHECK(strstr(g_log, "mode: procs after kill: wpa=0 hostapd=0 udhcpc=0 dhcp=0 www=0 captive=0 iw=1") != NULL,
          "17: step-1 verify logged the live iw before the -9");
    fake_proc_iw = 0;

    /* --- 18. v2.0.3: a stale UDP-67 holder (board 2026-12-01 00:58:
     *       port listening, no dhcp_server process) is killed in step 0
     *       and the switch completes --- */
    reset_fake();
    fake_udp67 = 1; fake_udp67_owner = 999;
    snprintf(fake_udp67_comm, sizeof(fake_udp67_comm), "%s", "stale_dhcp");
    pthread_mutex_lock(&g_lock);
    g_wifi_ok = 1; snprintf(g_wifi_ssid, sizeof(g_wifi_ssid), "%s", "iPhone 13");
    pthread_mutex_unlock(&g_lock);
    CHECK(mode_sm_start_ap() == 1, "18: start AP switch (stale UDP-67 holder present)");
    drive(200);
    CHECK(!mode_sm_active() && mode_sm_is_ap(), "18: switch completes after the holder is killed");
    CHECK(strstr(g_log, "mode: UDP 67 held by pid=999 (stale_dhcp), killing") != NULL,
          "18: log names the stale holder and its kill");
    mode_status(ms, sizeof(ms));
    CHECK(strstr(ms, "DHCP 运行中") != NULL, "18: AP status shows DHCP 运行中");
    fake_udp67 = 0; fake_udp67_owner = 0; fake_udp67_comm[0] = 0;

    /* --- 19. v2.0.3: the holder survives the kill -> the new server
     *       fails bind, the retry cannot free the port, verdict names
     *       it "DHCP 端口被占" (not a silent success) --- */
    reset_fake();
    fake_udp67 = 1; fake_udp67_owner = 999; fake_stuck_holder = 1;
    snprintf(fake_udp67_comm, sizeof(fake_udp67_comm), "%s", "stale_dhcp");
    pthread_mutex_lock(&g_lock);
    g_wifi_ok = 1; snprintf(g_wifi_ssid, sizeof(g_wifi_ssid), "%s", "iPhone 13");
    pthread_mutex_unlock(&g_lock);
    CHECK(mode_sm_start_ap() == 1, "19: start AP switch (holder will survive kill)");
    drive(200);
    CHECK(!mode_sm_active() && !mode_sm_is_ap(), "19: unkillable-holder switch finishes, not in AP mode");
    CHECK(!g_worker_busy, "19: busy cleared");
    mode_status(ms, sizeof(ms));
    CHECK(strstr(ms, "DHCP 端口被占") != NULL, "19: status says DHCP 端口被占");
    CHECK(strstr(g_log, "mode: UDP 67 still held after kill") != NULL,
          "19: log says the port stayed held after the kill");
    fake_udp67 = 0; fake_udp67_owner = 0; fake_udp67_comm[0] = 0; fake_stuck_holder = 0;

    /* --- 20. v2.0.4: AP->station soft switch -- the flagship: the
     *       soft commands ran, NO rmmod/insmod anywhere --- */
    reset_fake();
    fake_ap = 1;
    complete_after = 5;
    pthread_mutex_lock(&g_lock); g_ap_on = 1; pthread_mutex_unlock(&g_lock);
    CHECK(mode_sm_start_client() == 1, "20: start client switch (soft path)");
    drive(200);
    CHECK(!mode_sm_active(), "20: soft client switch finishes");
    CHECK(!mode_sm_is_ap() && g_wifi_ok == 1, "20: back in client mode, connected");
    { int n_down = 0, n_flush = 0, n_up = 0;
      cmd_count("ip link set wlan0 down", &n_down);
      cmd_count("ip addr flush dev wlan0", &n_flush);
      cmd_count("ip link set wlan0 up", &n_up);
      CHECK(n_down >= 1 && n_flush >= 1 && n_up >= 1, "20: soft commands ran (down + flush + up)"); }
    cmd_count("rmmod r8723bs", &n_rmmod);
    { int n_rmmod_cfg = 0, n_ins = 0;
      cmd_count("rmmod cfg80211", &n_rmmod_cfg); cmd_count("insmod", &n_ins);
      CHECK(n_rmmod == 0 && n_rmmod_cfg == 0 && n_ins == 0, "20: NO rmmod/insmod recorded on the whole switch"); }
    CHECK(strstr(g_log, "mode: soft switch: interface up, driver still loaded") != NULL,
          "20: log says soft switch done, driver still loaded");
    CHECK(strstr(g_log, "mode: type now managed") != NULL, "20: log says mode: type now managed");

    /* --- 21. v2.0.4: daemon leaves the wrong type -> ONE `iw set
     *       type` corrective round, switch still completes, no rmmod --- */
    /* client direction: wpa_supplicant leaves AP */
    reset_fake();
    fake_ap = 1; fake_wpa_leaves_ap = 1; complete_after = 5;
    pthread_mutex_lock(&g_lock); g_ap_on = 1; pthread_mutex_unlock(&g_lock);
    CHECK(mode_sm_start_client() == 1, "21: start client switch (wpa leaves AP)");
    drive(200);
    CHECK(!mode_sm_active() && !mode_sm_is_ap() && g_wifi_ok == 1, "21: client switch completes after the corrective round");
    { int n_set = 0; cmd_count("set type managed", &n_set);
      CHECK(n_set == 1, "21: iw set type managed ran exactly once"); }
    CHECK(strstr(g_log, "mode: type now managed (after iw set type managed)") != NULL,
          "21: log says type now managed after iw set type");
    cmd_count("rmmod r8723bs", &n_rmmod);
    CHECK(n_rmmod == 0, "21: no rmmod on the corrective path (client)");
    /* AP direction: hostapd leaves managed */
    reset_fake();
    fake_hostapd_leaves_managed = 1;
    pthread_mutex_lock(&g_lock);
    g_wifi_ok = 1; snprintf(g_wifi_ssid, sizeof(g_wifi_ssid), "%s", "iPhone 13");
    pthread_mutex_unlock(&g_lock);
    CHECK(mode_sm_start_ap() == 1, "21: start AP switch (hostapd leaves managed)");
    drive(200);
    CHECK(!mode_sm_active() && mode_sm_is_ap(), "21: AP switch completes after the corrective round");
    { int n_set = 0; cmd_count("set type __ap", &n_set);
      CHECK(n_set == 1, "21: iw set type __ap ran exactly once"); }
    CHECK(strstr(g_log, "mode: type now AP (after iw set type __ap)") != NULL,
          "21: log says type now AP after iw set type");
    cmd_count("rmmod r8723bs", &n_rmmod);
    CHECK(n_rmmod == 0, "21: no rmmod on the corrective path (AP)");

    /* --- 22. v2.0.4: soft switch fails -> fallback reload runs
     *       EXACTLY ONCE, switch completes --- */
    reset_fake();
    fake_wlan0 = 0;   /* soft switch fails at the wlan0 check */
    pthread_mutex_lock(&g_lock);
    g_wifi_ok = 1; snprintf(g_wifi_ssid, sizeof(g_wifi_ssid), "%s", "iPhone 13");
    pthread_mutex_unlock(&g_lock);
    CHECK(mode_sm_start_ap() == 1, "22: start AP switch (soft will fail, reload will succeed)");
    drive(200);
    CHECK(!mode_sm_active() && mode_sm_is_ap(), "22: switch completes via the fallback reload");
    CHECK(!g_worker_busy, "22: busy cleared");
    CHECK(strstr(g_log, "falling back to driver reload") != NULL, "22: log says the fallback was taken");
    cmd_count("rmmod r8723bs", &n_rmmod);
    CHECK(n_rmmod == 1, "22: exactly one rmmod r8723bs (the fallback)");
    CHECK(strstr(g_log, "mode switch: driver reload fallback done, continuing with mode daemons") != NULL,
          "22: log says the fallback reload finished");

    /* --- 23. v2.0.4: soft fails -> fallback reload OK -> the mode
     *       daemon STILL leaves the wrong type and `iw set type`
     *       fails too -> named verdict, NO second reload --- */
    reset_fake();
    fake_wlan0 = 0;   /* first soft failure: no interface */
    fake_hostapd_leaves_managed = 1;   /* hostapd never sets AP */
    fake_settype_fails = 1;            /* the corrective round fails too */
    pthread_mutex_lock(&g_lock);
    g_wifi_ok = 1; snprintf(g_wifi_ssid, sizeof(g_wifi_ssid), "%s", "iPhone 13");
    pthread_mutex_unlock(&g_lock);
    CHECK(mode_sm_start_ap() == 1, "23: start AP switch (soft fails, then hostapd + set-type fail)");
    drive(200);
    CHECK(!mode_sm_active() && !mode_sm_is_ap(), "23: second soft failure finishes the switch");
    CHECK(!g_worker_busy, "23: busy cleared");
    mode_status(ms, sizeof(ms));
    CHECK(strstr(ms, "切换失败") != NULL && strstr(ms, "hostapd 未能置成 AP 模式") != NULL,
          "23: status names the second soft failure (hostapd 未能置成 AP 模式)");
    cmd_count("rmmod r8723bs", &n_rmmod);
    CHECK(n_rmmod == 1, "23: exactly one reload total -- the second failure did NOT reload again");

    /* --- 24. v2.0.4: scan soft-resets WITHOUT reloading, finds the
     *       canned SSIDs --- */
    reset_fake();
    pthread_mutex_lock(&g_lock); g_worker_busy = 1; pthread_mutex_unlock(&g_lock);
    scan_thread(NULL);
    CHECK(!g_worker_busy, "24: scan thread finished, busy cleared");
    CHECK(g_scan_n == 2, "24: scan found the 2 canned SSIDs");
    CHECK(strstr(g_scan_list[0], "iPhone 13") != NULL && strstr(g_scan_list[1], "ChinaNet-b66b") != NULL,
          "24: scan list has iPhone 13 + ChinaNet-b66b");
    cmd_count("rmmod r8723bs", &n_rmmod);
    CHECK(n_rmmod == 0, "24: scan ran with NO rmmod");
    CHECK(strstr(g_log, "scan: soft reset before scan") != NULL, "24: log says soft reset before scan");

    /* --- 25. v2.0.4: restart-module soft path succeeds, no rmmod --- */
    reset_fake();
    pthread_mutex_lock(&g_lock); g_worker_busy = 1; pthread_mutex_unlock(&g_lock);
    restart_wifi_thread(NULL);
    CHECK(!g_worker_busy, "25: restart thread finished, busy cleared");
    CHECK(strstr(g_wifi_status, "网络模块已重启") != NULL, "25: status says 网络模块已重启");
    cmd_count("rmmod r8723bs", &n_rmmod);
    CHECK(n_rmmod == 0, "25: restart ran with NO rmmod");
    CHECK(strstr(g_log, "restart wifi module: soft reset done (no driver reload)") != NULL,
          "25: log says soft reset done, no driver reload");

    /* --- 26. v2.0.4: restart-module soft reset fails -> one reload
     *       fallback, restart completes --- */
    reset_fake();
    fake_wlan0 = 0;   /* soft reset fails at the wlan0 check */
    pthread_mutex_lock(&g_lock); g_worker_busy = 1; pthread_mutex_unlock(&g_lock);
    restart_wifi_thread(NULL);
    CHECK(!g_worker_busy, "26: restart thread finished, busy cleared");
    CHECK(strstr(g_wifi_status, "网络模块已重启") != NULL, "26: status says 网络模块已重启 after the fallback");
    cmd_count("rmmod r8723bs", &n_rmmod);
    CHECK(n_rmmod == 1, "26: exactly one rmmod (the fallback)");
    CHECK(strstr(g_log, "restart wifi module: soft reset failed, falling back to driver reload") != NULL,
          "26: log says the soft reset failed and fell back");
    CHECK(strstr(g_log, "restart wifi module: driver reload fallback done") != NULL,
          "26: log says the fallback reload finished");

    /* --- 27. v2.0.4: scan soft reset fails -> one reload fallback,
     *       scan still completes --- */
    reset_fake();
    fake_wlan0 = 0;   /* soft reset fails at the wlan0 check */
    pthread_mutex_lock(&g_lock); g_worker_busy = 1; pthread_mutex_unlock(&g_lock);
    scan_thread(NULL);
    CHECK(!g_worker_busy, "27: scan thread finished, busy cleared");
    CHECK(g_scan_n == 2, "27: scan found the 2 canned SSIDs after the fallback");
    cmd_count("rmmod r8723bs", &n_rmmod);
    CHECK(n_rmmod == 1, "27: exactly one rmmod (the fallback)");
    CHECK(strstr(g_log, "scan: soft reset failed, falling back to driver reload") != NULL,
          "27: log says the soft reset failed and fell back");

    printf(failures ? "MODE_SM TEST: %d FAILURES\n" : "MODE_SM TEST: all checks passed\n", failures);
    return failures ? 1 : 0;
}
