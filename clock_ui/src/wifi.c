/* wifi.c -- v1.5: driver release/reload discipline (see below). */
#include "wifi.h"
#include "dbg.h"
#include "net.h"
#include "mode_sm.h"   /* v2.0.2: connect_new checks mode_sm_has_fail() */

char g_new_ssid[64] = "", g_new_pass[128] = "";

/* v1.5: WiFi driver must be cleanly released before it is loaded again.
 * Board evidence (2026-11-30): after reboot + re-running the app, the
 * driver sometimes hits "sunxi-mmc 1c10000.mmc: data error, sending stop
 * command" + "RTL8723BS: ERROR sd_recv_rxfifo: alloc recvbuf FAIL!".
 * reboot is kernel-only: the 8723BS chip stays powered, SDIO is not
 * reset, and a wpa_supplicant that was still connected / wlan0 still up
 * leaves stale state (unfreed recv buffers, a half-finished SDIO
 * transfer) that collides with the reloaded driver. Rules from v1.5 on:
 *  (1) if wlan0 exists AND wpa_state=COMPLETED AND it has an IP, REUSE
 *      it -- never reload the driver;
 *  (2) otherwise stop cleanly first (kill wpa_supplicant, wlan0 down,
 *      rmmod r8723bs + cfg80211) and only then insmod again. Never
 *      insmod a second time without the unload first.
 * v2.0.4: rule (2) above is now SOFT-first: the mode switch, scan
 * and restart-module flap the interface (down + flush + up, daemon
 * sets the type) instead of rmmod/insmod, because rmmod wedges in
 * rtw_ndev_uninit (board 2026-12-01 01:57, 8s unload timeout). The
 * rmmod path (wifi_reset_driver) is kept only as a one-shot fallback
 * when the soft path fails. */
/* v2.0.3: driver-reset quiet window (see common.h). While set, no new
 * wifi command may be issued: the probes below return "not connected"
 * without touching wpa_cli / the driver, and run_thread() (common.c)
 * refuses to start scan/connect/download workers. Logged once per
 * quiet period, so a skipped probe is visible in the serial log.
 * v2.0.4: the quiet window now opens at mode-switch start (mode_sm.c,
 * ms_begin) as a probe-pause while the interface flaps, and stays for
 * the reload fallback only; the soft switch / soft reset never set it
 * (no rmmod runs there). wifi_reset_driver() still sets it around the
 * unload, as before. */
static int quiet_logged = 0;
static int wifi_quiet_check(void)
{
    if (!g_wifi_quiet) { quiet_logged = 0; return 0; }
    if (!quiet_logged) {
        quiet_logged = 1;
        log_add("wifi: probe paused for driver reset (quiet window)");
    }
    return 1;
}

/* --- Test injection (host tests only; production never calls the setters) --- */
static int (*wifi_shell_fn)(const char *cmd) = NULL;   /* default: run_cmd */
static int (*wifi_file_fn)(const char *path) = NULL;   /* default: access(path, F_OK) == 0 */
/* v2.0.4: the soft reset (down/flush/up, no rmmod) must be testable
 * without a board: the host fake records every shell command and
 * drives `iw scan` output through a canned file, so the "no rmmod"
 * assertion is provable (see test_mode_sm.c). Only the reset / scan /
 * restart paths below go through these wrappers; the probes and the
 * connect threads keep run_cmd/popen (they are not exercised by the
 * mode-switch tests). */
static int wifi_shell(const char *cmd)
{
    if (wifi_shell_fn) return wifi_shell_fn(cmd);
    return run_cmd(cmd);
}
static int wifi_file_exists(const char *path)
{
    if (wifi_file_fn) return wifi_file_fn(path);
    return access(path, F_OK) == 0;
}
void wifi_set_shell(int (*fn)(const char *cmd)) { wifi_shell_fn = fn; }
void wifi_set_filecheck(int (*fn)(const char *path)) { wifi_file_fn = fn; }

static int wifi_is_connected(void)
{
    if (wifi_quiet_check()) return 0;
    int completed = 0, has_ip = 0;
    FILE *f = popen("wpa_cli -i wlan0 status 2>/dev/null | grep wpa_state=", "r");
    if (f) { char l[128]; while (fgets(l, sizeof(l), f)) if (strstr(l, "COMPLETED")) completed = 1; pclose(f); }
    f = popen("ip -4 addr show wlan0 2>/dev/null | grep 'inet '", "r");
    if (f) { char l[128]; if (fgets(l, sizeof(l), f)) has_ip = 1; pclose(f); }
    return completed && has_ip;
}

/* v1.9.3: probe the live link state in one go -- wpa_state + current
 * ssid (from `wpa_cli status`) + whether wlan0 has an IPv4 address.
 * Returns 1 if wpa_state==COMPLETED. state/ssid are "" when
 * wpa_supplicant is not answering (e.g. just killed); any of the out
 * pointers may be NULL to skip that field. */
static int wifi_probe(char *state, size_t nstate, char *ssid, size_t nssid, int *has_ip)
{
    if (state && nstate) state[0] = 0;
    if (ssid && nssid) ssid[0] = 0;
    if (has_ip) *has_ip = 0;
    if (wifi_quiet_check()) return 0;
    int completed = 0;
    FILE *f = popen("wpa_cli -i wlan0 status 2>/dev/null | grep -E '^(wpa_state|ssid)='", "r");
    if (f) {
        char l[128];
        while (fgets(l, sizeof(l), f)) {
            l[strcspn(l, "\r\n")] = 0;
            if (strncmp(l, "wpa_state=", 10) == 0) {
                if (state && nstate) snprintf(state, nstate, "%s", l + 10);
                if (!strcmp(l + 10, "COMPLETED")) completed = 1;
            } else if (strncmp(l, "ssid=", 5) == 0) {
                if (ssid && nssid) snprintf(ssid, nssid, "%s", l + 5);
            }
        }
        pclose(f);
    }
    if (has_ip) {
        f = popen("ip -4 addr show wlan0 2>/dev/null | grep 'inet '", "r");
        if (f) { char l[128]; if (fgets(l, sizeof(l), f)) *has_ip = 1; pclose(f); }
    }
    return completed;
}

/* v1.9.3: poll for a real connection for up to timeout_s seconds (1s
 * steps). The old code did sleep(2) + one udhcpc + one check -- if the
 * AP was still ASSOCIATING at that instant the attempt was declared
 * failed even though it would have completed seconds later (board
 * 2026-11-30: iPhone 13 connected fine, the screen still said failed).
 * udhcpc runs only AFTER wpa_state reaches COMPLETED: running it
 * earlier is useless, it exits before association finishes and no
 * DHCP client is left to fetch the lease. At most 2 udhcpc tries.
 * want_ssid may be NULL/"" (any network counts) or a specific SSID.
 * Returns 1 on COMPLETED + matching SSID + IP. last_state gets the
 * last wpa_state seen ("" if wpa_supplicant never answered).
 * v2.0.2: every wait line carries want=<target SSID>. The ssid= field
 * comes from `wpa_cli status`, which is EMPTY until the link is
 * COMPLETED -- that is expected display, not a bug (board 2026-11-30
 * 23:09: ssid= was empty at every tick while ChinaNet-b66b looped
 * ASSOCIATING, which looked like "no SSID at all" in the log). The
 * want= field is the target, so the log alone identifies which AP
 * failed. */
static int wait_wifi_connected(int timeout_s, const char *want_ssid,
                               char *last_state, size_t nls)
{
    char state[64] = "", ssid[64] = "", prev[64] = "";
    int has_ip = 0, dhcp_tries = 0;
    if (last_state && nls) last_state[0] = 0;
    for (int t = 0; t <= timeout_s; t++) {
        int completed = wifi_probe(state, sizeof(state), ssid, sizeof(ssid), &has_ip);
        if (last_state && nls) snprintf(last_state, nls, "%s", state);
        if (completed && (!want_ssid || !want_ssid[0] || !strcmp(ssid, want_ssid))) {
            if (has_ip) {
                if (t > 0) { char b[192]; snprintf(b, sizeof(b), "wait: connected after %ds (ssid=%s)", t, ssid); log_add(b); }
                return 1;
            }
            if (dhcp_tries < 2) {
                dhcp_tries++;
                char b[192]; snprintf(b, sizeof(b), "wait: COMPLETED (ssid=%s) but no IP yet, udhcpc try %d/2 ...", ssid, dhcp_tries); log_add(b);
                run_cmd("udhcpc -i wlan0 -n -q -t 3");
                ensure_dns();
                completed = wifi_probe(state, sizeof(state), ssid, sizeof(ssid), &has_ip);
                if (last_state && nls) snprintf(last_state, nls, "%s", state);
                if (completed && has_ip && (!want_ssid || !want_ssid[0] || !strcmp(ssid, want_ssid))) return 1;
            }
        }
        if (t < timeout_s) {
            /* log state changes + every 5s, so the board log shows the
             * attempt really waited instead of giving up instantly.
             * v2.0.2: want= names the target SSID (ssid= from wpa_cli
             * is empty until COMPLETED -- see the header comment). */
            if (strcmp(prev, state) != 0 || (t % 5 == 0 && t > 0)) {
                char b[256]; snprintf(b, sizeof(b), "wait: t=%ds want=%s wpa_state=%s ssid=%s", t, (want_ssid && want_ssid[0]) ? want_ssid : "(any)", state[0] ? state : "(none)", ssid); log_add(b);
                snprintf(prev, sizeof(prev), "%s", state);
            }
            sleep(1);
        }
    }
    return 0;
}
/* v2.0.1: public wrapper around the static wifi_probe, for mode_sm.c. */
int wifi_probe_pub(char *state, size_t nstate, char *ssid, size_t nssid, int *has_ip)
{
    return wifi_probe(state, nstate, ssid, nssid, has_ip);
}
/* v2.0.3 (symptom C, board 2026-12-01 00:18): single source of truth
 * for "are we online right now" -- probes the LIVE state (wlan0 up +
 * wpa_state=COMPLETED + has IP), NOT the cached g_wifi_ok flag. The
 * flag goes stale when a connection completes AFTER a verdict already
 * failed it: ms_finish_fail sets g_wifi_ok=0, but wpa_supplicant keeps
 * associating and completes seconds later, and no path re-set the flag
 * (wifi_connect_saved_inner never set it on success either -- fixed
 * below). On a live connection this heals the flag (sets g_wifi_ok=1
 * + g_wifi_ssid) so every later reader sees the truth; on failure it
 * leaves the flag alone. Callers: the 随机壁纸 gate (ui_wp.c) and the
 * wp auto-update trigger (ui_poll.c). Returns 1 iff live-connected. */
int wifi_live_connected(void)
{
    char state[64] = "", ssid[64] = "";
    int has_ip = 0;
    int completed = wifi_probe(state, sizeof(state), ssid, sizeof(ssid), &has_ip);
    if (completed && has_ip) {
        pthread_mutex_lock(&g_lock);
        g_wifi_ok = 1;
        if (ssid[0]) snprintf(g_wifi_ssid, sizeof(g_wifi_ssid), "%s", ssid);
        pthread_mutex_unlock(&g_lock);
        char b[160];
        snprintf(b, sizeof(b), "wifi: live probe: connected (ssid=%s), g_wifi_ok healed", ssid[0] ? ssid : "(unknown)");
        log_add(b);
        return 1;
    }
    return 0;
}
/* v2.0.3: bounded module unload, shared by wifi_reset_driver() (worker
 * threads), the boot SM LOADING/OFF steps and -- in its own copy -- the
 * mode-switch state machine (mode_sm.c, same command strings).
 * Board 2026-12-01 00:37: `rmmod r8723bs` run synchronously via
 * system() on the UI thread wedged the whole app inside the driver's
 * module-exit (rtw_ndev_uninit waits for its cmd thread / an
 * in-progress scan / SDIO responses, no timeout). While system()
 * blocks in rmmod, NO poll tick runs, so even the per-state watchdog
 * cannot fire. Now rmmod runs in the BACKGROUND (`rmmod ... &`,
 * returns at once) and the caller polls /sys/module for disappearance
 * against a deadline (r8723bs 8s, cfg80211 5s, one retry each). A stuck
 * unload returns -1 with a logged reason instead of hanging; the
 * caller must NOT insmod on top of a still-loaded driver.
 * State is kept in statics so both the tick-driven boot SM (one call
 * per 200ms poll tick) and the sync worker path (sleep(1) between
 * calls) can drive the same machine. */
#define WIFI_RMMOD_R8723BS_MS 8000
#define WIFI_RMMOD_CFG_MS     5000
static int unload_phase = 0;        /* 0=idle, 1=r8723bs, 2=cfg80211 */
static long unload_deadline_ms = 0;
static int unload_retried = 0;

static int wifi_rmmod_still_running(void)
{
    return wifi_shell("pidof rmmod >/dev/null 2>&1") == 0;
}

static void wifi_unload_begin(void)
{
    /* quiet window already set by the caller (wifi_reset_driver /
     * boot SM LOADING step 1 / OFF step 0) before any driver command. */
    log_add("wifi unload: rmmod r8723bs started (background, 8s deadline)");
    wifi_shell("rmmod r8723bs 2>/dev/null &");
    unload_phase = 1;
    unload_deadline_ms = now_ms() + WIFI_RMMOD_R8723BS_MS;
    unload_retried = 0;
}

/* One unload step. Returns 0 = still unloading (call again),
 * 1 = both modules gone, -1 = failed (reason already logged). */
static int wifi_unload_tick(void)
{
    if (unload_phase == 1) {
        if (!wifi_file_exists("/sys/module/r8723bs")) {
            log_add("wifi unload: rmmod r8723bs rc=0 still loaded=0");
            wifi_shell("rmmod cfg80211 2>/dev/null &");
            log_add("wifi unload: rmmod cfg80211 started (background, 5s deadline)");
            unload_phase = 2;
            unload_deadline_ms = now_ms() + WIFI_RMMOD_CFG_MS;
            unload_retried = 0;
            return 0;
        }
        if (now_ms() > unload_deadline_ms) {
            if (wifi_rmmod_still_running()) {
                log_add("wifi unload: rmmod r8723bs rc=timeout still loaded=1 (rmmod process still alive, likely D state)");
                log_add("wifi unload: 驱动卸载超时（rmmod r8723bs 卡住，可能处于 D 状态，只能断电重启）");
                unload_phase = 0;
                return -1;
            }
            if (!unload_retried) {
                unload_retried = 1;
                log_add("wifi unload: rmmod r8723bs incomplete, retrying once ...");
                wifi_shell("rmmod r8723bs 2>/dev/null &");
                unload_deadline_ms = now_ms() + WIFI_RMMOD_R8723BS_MS;
                return 0;
            }
            log_add("wifi unload: rmmod r8723bs rc=1 still loaded=1");
            log_add("wifi unload: 驱动卸载失败（r8723bs 仍在）");
            unload_phase = 0;
            return -1;
        }
        return 0;
    }
    if (unload_phase == 2) {
        if (!wifi_file_exists("/sys/module/cfg80211")) {
            log_add("wifi unload: rmmod cfg80211 rc=0 still loaded=0");
            unload_phase = 0;
            return 1;
        }
        if (now_ms() > unload_deadline_ms) {
            if (wifi_rmmod_still_running()) {
                log_add("wifi unload: rmmod cfg80211 rc=timeout still loaded=1 (rmmod process still alive, likely D state)");
                log_add("wifi unload: 驱动卸载超时（rmmod cfg80211 卡住，可能处于 D 状态，只能断电重启）");
                unload_phase = 0;
                return -1;
            }
            if (!unload_retried) {
                unload_retried = 1;
                log_add("wifi unload: rmmod cfg80211 incomplete, retrying once ...");
                wifi_shell("rmmod cfg80211 2>/dev/null &");
                unload_deadline_ms = now_ms() + WIFI_RMMOD_CFG_MS;
                return 0;
            }
            log_add("wifi unload: rmmod cfg80211 rc=1 still loaded=1");
            log_add("wifi unload: 驱动卸载失败（cfg80211 仍在）");
            unload_phase = 0;
            return -1;
        }
        return 0;
    }
    return 1;   /* idle: nothing to unload */
}

/* v2.0.4: this is now the RELOAD FALLBACK, not the first step any
 * more. The mode switch (mode_sm.c), scan and restart-module all try
 * the soft reset first (wifi_soft_reset, no rmmod) and call this only
 * when the soft path fails. The boot SM and the connect threads still
 * call it directly (a missing wlan0 at boot / before a connect has
 * no soft path to try). */
static int wifi_reset_driver(void)
{
    log_add("wifi reset: stopping old wpa_supplicant ...");
    wifi_shell("killall wpa_supplicant 2>/dev/null; rm -f /var/run/wpa_supplicant/wlan0; sleep 1");
    log_add("wifi reset: wlan0 down, unloading r8723bs ...");
    /* v1.9.3: flush the old address too -- a stale lease from the
     * previous network would otherwise make a later IP check pass
     * while the new network is still associating. */
    wifi_shell("ip link set wlan0 down 2>/dev/null; ip addr flush dev wlan0 2>/dev/null; sleep 1");
    /* v2.0.3: quiet window + bounded unload (see wifi_unload_tick).
     * Returns 0 on unload failure -- the caller must NOT insmod. */
    g_wifi_quiet = 1;
    log_add("wifi: quiet window open (driver reset starting)");
    wifi_unload_begin();
    int r = 0, guard = 0;
    while ((r = wifi_unload_tick()) == 0 && guard++ < 200) sleep(1);
    if (r != 1) {
        g_wifi_quiet = 0;
        log_add("wifi reset: unload failed, giving up (no insmod)");
        return 0;
    }
    log_add("wifi reset: reloading driver ...");
    wifi_shell("insmod " KO_PATH "/cfg80211.ko 2>/dev/null; insmod " KO_PATH "/r8723bs.ko; sleep 2");
    /* v1.9: verify wlan0 actually came back; the old code assumed it and
     * went on to start wpa_supplicant against a missing interface. */
    if (!wifi_file_exists("/sys/class/net/wlan0")) {
        log_add("wifi reset: wlan0 missing after insmod, retrying insmod once ...");
        wifi_shell("sleep 1; insmod " KO_PATH "/cfg80211.ko 2>/dev/null; insmod " KO_PATH "/r8723bs.ko; sleep 2");
    }
    if (!wifi_file_exists("/sys/class/net/wlan0")) {
        g_wifi_quiet = 0;
        log_add("wifi reset: wlan0 STILL missing after retry -- driver load failed");
        return 0;
    }
    wifi_shell("ip link set wlan0 up; sleep 1");   /* v1.9: let the interface settle */
    /* v2.0.2: driver reload lets kernel printk draw into fb0 via fbcon;
     * ask the UI thread for one full repaint (LVGL calls are not safe
     * from this worker thread, so only set the flag here). */
    pthread_mutex_lock(&g_lock); g_need_repaint = 1; pthread_mutex_unlock(&g_lock);
    g_wifi_quiet = 0;
    log_add("wifi: quiet window closed (driver back up)");
    return 1;
}

/* v2.0.4: SOFT reset -- kill the station daemons, flap the interface
 * (down + flush + up), set managed mode and verify it, NO rmmod.
 * This is the FIRST step of the scan path and the restart-module
 * button; the driver reload (wifi_reset_driver) runs only when this
 * returns 0. Same "no auto-reconnect" semantics as the v1.9.2
 * restart: the radio comes back up but unassociated. The quiet
 * window is NOT touched here (no rmmod runs); the caller sets it
 * only for the reload fallback. Returns 1 on success, 0 on failure
 * (reason already logged). */
static int wifi_soft_reset(void)
{
    log_add("wifi soft reset: kill wpa, interface down + flush + up (no driver reload) ...");
    wifi_shell("killall wpa_supplicant 2>/dev/null; killall udhcpc 2>/dev/null; rm -f /var/run/wpa_supplicant/wlan0; sleep 1");
    wifi_shell("ip link set wlan0 down 2>/dev/null; ip addr flush dev wlan0 2>/dev/null; sleep 1");
    wifi_shell("ip link set wlan0 up; sleep 1");
    if (!wifi_file_exists("/sys/class/net/wlan0")) {
        log_add("wifi soft reset: wlan0 未出现（软重置）");
        return 0;
    }
    if (wifi_shell("iw dev wlan0 info 2>/dev/null | grep -q \"type managed\"") != 0) {
        log_add("wifi soft reset: type is not managed, trying iw set type managed ...");
        wifi_shell("ip link set wlan0 down 2>/dev/null; iw dev wlan0 set type managed 2>/dev/null; ip link set wlan0 up; sleep 1");
        if (wifi_shell("iw dev wlan0 info 2>/dev/null | grep -q \"type managed\"") != 0) {
            log_add("wifi soft reset: 未能置成 managed 模式");
            return 0;
        }
        log_add("wifi soft reset: type now managed (after iw set type managed)");
    } else {
        log_add("wifi soft reset: type now managed");
    }
    return 1;
}

/* v1.5: best-effort cleanup when the app exits (SIGINT/SIGTERM path:
 * main.c calls this after the main loop stops). Frees the driver state
 * so the next run does not collide with a stale wpa_supplicant/wlan0.
 * SIGKILL cannot be caught -- a `kill -9` run still needs the reset in
 * wifi_connect_saved_inner() on the next start, which is why the reset
 * lives there too. */
void wifi_shutdown(void)
{
    printf("[wifi] shutdown: stopping wpa_supplicant, wlan0 down\n");
    fflush(stdout);
    run_cmd("killall wpa_supplicant 2>/dev/null; rm -f /var/run/wpa_supplicant/wlan0");
    run_cmd("ip link set wlan0 down 2>/dev/null");
}


int wifi_connect_saved_inner(void)
{
    char ssid[64] = "";
    if (!read_saved_ssid(ssid, sizeof(ssid))) {
        log_add("no saved ssid in /etc/wpa_supplicant.conf");
        set_status("无可用 WiFi");
        return 0;
    }
    pthread_mutex_lock(&g_lock); snprintf(g_wifi_ssid, sizeof(g_wifi_ssid), "%s", ssid); pthread_mutex_unlock(&g_lock);
    char buf[192];
    snprintf(buf, sizeof(buf), "connecting to saved ssid: %s", ssid); log_add(buf);
    set_status("正在连接");
    /* v1.5: reuse a live connection, else clean reset + reload (see the
     * comment at the top of this file). Never insmod without unload. */
    if (wifi_is_connected()) {
        log_add("wifi: already CONNECTED, reusing wlan0 (no driver reload)");
        set_status("已连接");
        ensure_dns();
        /* v2.0.3: the old code returned 1 here WITHOUT setting
         * g_wifi_ok -- the flag stayed 0 while the link was up, so the
         * 随机壁纸 gate (which read only the flag) said "无网络" after
         * a restore (symptom C). Every path that reaches "connected"
         * must set the flag. */
        pthread_mutex_lock(&g_lock); g_wifi_ok = 1; pthread_mutex_unlock(&g_lock);
        return 1;
    }
    log_add("wifi: not connected, clean reset before loading driver");
    /* v2.0.3: a failed unload returns 0 -- do not start wpa_supplicant
     * against a wedged driver. */
    if (!wifi_reset_driver()) {
        log_add("wifi: driver reset failed (unload timeout/failure), giving up");
        set_status("连接失败（驱动卸载超时）");
        return 0;
    }
    /* v1.9: do not start wpa_supplicant against a missing interface --
     * wait up to 3s for wlan0, then fail loudly instead of hanging in
     * "正在连接" forever. */
    int waited = 0;
    while (!file_exists("/sys/class/net/wlan0") && waited < 3) { sleep(1); waited++; }
    if (!file_exists("/sys/class/net/wlan0")) {
        log_add("wifi: wlan0 never appeared after driver reload, giving up");
        set_status("连接失败");
        return 0;
    }
    run_cmd("mkdir -p /var/run/wpa_supplicant");
    run_cmd("wpa_supplicant -B -i wlan0 -c " CONF_PATH);
    /* v1.9.3: poll up to 20s for COMPLETED+IP instead of sleep(2) +
     * one udhcpc + one check -- the old single check failed slow
     * associating APs even when they connected seconds later. */
    char last_state[64] = "";
    int ok = wait_wifi_connected(20, ssid, last_state, sizeof(last_state));
    char cur_ssid[64] = ""; int has_ip = 0;
    wifi_probe(NULL, 0, cur_ssid, sizeof(cur_ssid), &has_ip);
    char vb[256];
    snprintf(vb, sizeof(vb), "wifi verdict: ssid=%s wpa_state=%s has_ip=%d ok=%d",
             ssid, last_state[0] ? last_state : "(none)", has_ip, ok);
    log_add(vb);
    if (ok) {
        char okb[128]; snprintf(okb, sizeof(okb), "已连接 %s", ssid); set_status(okb); log_add("wifi connected");
        /* v2.0.3: same flag healing as the reuse path above -- the old
         * code left g_wifi_ok=0 here too (symptom C). */
        pthread_mutex_lock(&g_lock); g_wifi_ok = 1; pthread_mutex_unlock(&g_lock);
    }
    else {
        set_status("连接失败");
        /* v1.4: one summary line with SSID + wpa_state (board 2026-11-30
         * stuck at ASSOCIATING; the per-line wpa_cli output above is
         * easy to miss in the scrolling log). Assoc failure itself is
         * NOT fixed here -- likely the H3C AP, see README v1.4. */
        char fb[256];
        snprintf(fb, sizeof(fb), "wifi connect FAILED ssid=%s wpa_state=%s",
                 ssid, last_state[0] ? last_state : "(unknown)");
        log_add(fb);
    }
    return ok;
}
/* ------------------------------------------------------------------ */
/* v1.6 boot WiFi state machine -- MAIN THREAD ONLY, no pthread.        */
/* Board evidence 2026-11-30 (dbg / wifitrace / wifiidle bisect):       */
/*   - nowifi (thread never created) survives, scr_conn draws fine;     */
/*   - wifiidle (thread created, does nothing but print) ALSO segfaults */
/*     right after [init 31], before its first TR line.                 */
/* So the crash is in pthread_create / new-thread startup itself        */
/* (static glibc, 8MB default stack mmap, 64MB board, 5.2 kernel),      */
/* NOT in any WiFi code and NOT in LVGL drawing. Fix: never create a    */
/* thread on the boot path. WiFi/8723 stays OFF at startup; only after  */
/* the boot bar finishes and scr_conn is shown does this state machine  */
/* (one short step per 200ms ui_poll tick) load the driver, try to      */
/* connect with a 10s timeout, sync NTP on success, then turn WiFi +    */
/* driver OFF again and show the "进入菜单" button.                     */
/* v1.7 change (user decision 2026-11-30 17:30: "连上就保持 WiFi 开着， */
/* 超时才关"): on SUCCESS the WiFi stays ON -- no OFF state,            */
/* wpa_supplicant keeps running, wlan0 stays up, driver stays loaded.  */
/* Only the timeout / no-saved-ssid path still goes to OFF. NTP outcome */
/* no longer decides WiFi's fate: even if all 3 NTP hosts fail, a       */
/* successful connection stays up (time can be synced later from the    */
/* menu). Menu button is shown in both paths, same as v1.6.             */
/* ------------------------------------------------------------------ */

typedef enum {
    WIFI_SM_IDLE = 0,   /* not started yet (boot bar still running) */
    WIFI_SM_LOADING,    /* insmod driver, wlan0 up */
    WIFI_SM_CONNECTING, /* wpa_supplicant + udhcpc, poll for COMPLETED */
    WIFI_SM_NTP,        /* one NTP host per tick (sntp_once, reused code) */
    WIFI_SM_OFF,        /* unload driver (v2.1: no menu button any more) */
    WIFI_SM_DONE        /* terminal: attempt over, ui_poll auto-jumps to scr_time */
} wifi_sm_state_t;

static wifi_sm_state_t sm_state = WIFI_SM_IDLE;
static int sm_step = 0;
static int sm_step_retry = 0;   /* v1.9: one insmod retry in LOADING step 4 */
static int sm_dhcp_tries = 0;   /* v1.9.3: extra udhcpc runs in CONNECTING (see below) */
static long sm_connect_deadline_ms = 0;   /* 10s from start of CONNECTING */
static int sm_result_ok = 0;              /* 1 = connected within timeout */
static int sm_ntp_host = 0;               /* NTP host index for WIFI_SM_NTP */
static char sm_final_status[128] = "连接超时";  /* shown when OFF finishes */

void wifi_sm_start(void)
{
    if (sm_state != WIFI_SM_IDLE) return;
    char ssid[64] = "";
    if (!read_saved_ssid(ssid, sizeof(ssid))) {
        log_add("wifi SM: no saved ssid in /etc/wpa_supplicant.conf");
        set_status("无可用 WiFi");
        snprintf(sm_final_status, sizeof(sm_final_status), "无可用 WiFi");
        TR(40, "wifi SM start: no saved ssid, going straight to OFF");
        sm_result_ok = 0;
        sm_state = WIFI_SM_OFF; sm_step = 0;
        return;
    }
    pthread_mutex_lock(&g_lock);
    snprintf(g_wifi_ssid, sizeof(g_wifi_ssid), "%s", ssid);
    g_wifi_done = 0; g_wifi_ok = 0;
    pthread_mutex_unlock(&g_lock);
    char buf[192];
    snprintf(buf, sizeof(buf), "wifi SM: boot attempt, saved ssid: %s", ssid);
    log_add(buf);
    set_status("正在连接");
    TR(40, "wifi SM start: LOADING ssid=%s", ssid);
    sm_state = WIFI_SM_LOADING; sm_step = 0;
}

int wifi_sm_active(void) { return sm_state != WIFI_SM_IDLE && sm_state != WIFI_SM_DONE; }

/* v2.1: host-test hook ONLY (test_conn_jump.c) -- force the state
 * machine into DONE with the given outcome, so the ui_poll auto-jump
 * can be tested without a board, a driver or a shell. Production code
 * never calls this; the real SM reaches DONE through its own steps. */
void wifi_sm_force_done(int ok)
{
    pthread_mutex_lock(&g_lock);
    g_wifi_ok = ok ? 1 : 0; g_wifi_done = 1;
    pthread_mutex_unlock(&g_lock);
    sm_state = WIFI_SM_DONE;
}

/* v1.7: success finish -- WiFi stays ON. wpa_supplicant keeps running,
 * wlan0 stays up, driver stays loaded. Called after NTP (sync ok, or
 * settimeofday failed, or all 3 hosts failed -- NTP outcome does not
 * decide WiFi's fate). Exit path (SIGINT/SIGTERM -> wifi_shutdown())
 * still releases WiFi cleanly. */
static void wifi_sm_finish_keep_on(void)
{
    set_status(sm_final_status);   /* "已连接" */
    TR(44, "wifi SM: KEEP ON (connected, driver stays loaded), ok=1");
    /* v2.1: no menu button any more -- ui_poll_cb auto-jumps to
     * scr_time when it sees DONE + g_wifi_done (see the scr_conn
     * branch). */
    TR(45, "wifi SM: state DONE (ui_poll auto-jumps to scr_time)");
    sm_state = WIFI_SM_DONE;
}

/* One short step per 200ms tick. Each step is a single fast command or a
 * single poll; the only blocking calls are udhcpc (-n -q -t 3, bounded)
 * and one sntp_once() per NTP tick (3s socket timeouts, reused code). */
void wifi_sm_tick(void)
{
    if (sm_state == WIFI_SM_IDLE || sm_state == WIFI_SM_DONE) return;

    switch (sm_state) {
    case WIFI_SM_LOADING:
        switch (sm_step) {
        case 0:   /* v1.5 rule (1): live connection? reuse, never reload */
            if (wifi_is_connected()) {
                log_add("wifi SM: already CONNECTED, reusing wlan0 (no driver reload)");
                char rb[128]; snprintf(rb, sizeof(rb), "已连接 %s", g_wifi_ssid);
                set_status(rb);
                snprintf(sm_final_status, sizeof(sm_final_status), "%s", rb);
                ensure_dns();
                sm_result_ok = 1;
                pthread_mutex_lock(&g_lock); g_wifi_ok = 1; g_wifi_done = 1; pthread_mutex_unlock(&g_lock);
                TR(42, "wifi SM: reused live connection, -> NTP");
                sm_state = WIFI_SM_NTP; sm_step = 0; sm_ntp_host = 0;
            } else {
                log_add("wifi SM: not connected, clean reset before loading driver");
                sm_step = 1;
            }
            break;
        case 1:
            log_add("wifi SM: stopping old wpa_supplicant ...");
            run_cmd("killall wpa_supplicant 2>/dev/null; rm -f /var/run/wpa_supplicant/wlan0");
            /* v2.0.3: quiet window opens here -- no wifi command until
             * the driver is back up (see common.h). */
            g_wifi_quiet = 1;
            log_add("wifi: quiet window open (driver reset starting)");
            sm_step = 2;
            break;
        case 2:
            /* v1.9.3: flush the stale lease too (same reason as wifi_reset_driver) */
            run_cmd("ip link set wlan0 down 2>/dev/null; ip addr flush dev wlan0 2>/dev/null");
            sm_step = 3;
            break;
        case 3:
            /* v2.0.3: bounded unload (was: synchronous rmmod that could
             * wedge the UI thread inside rtw_ndev_uninit -- board
             * 2026-12-01 00:37). Launch in the background, poll in
             * step 4. */
            log_add("wifi SM: unloading r8723bs ...");
            wifi_unload_begin();
            sm_step = 4;
            break;
        case 4: {
            int ur = wifi_unload_tick();
            if (ur == 0) break;   /* still unloading: next tick polls again */
            if (ur < 0) {
                /* unload failed (timeout/failure) -- do NOT insmod on
                 * top of a still-loaded driver, and do NOT go to OFF
                 * (its rmmod would wedge the same way). Land in DONE,
                 * driver left loaded + wlan0 down: a defined state the
                 * user can retry from (ui_poll shows the reason 2s,
                 * then auto-jumps to scr_time). */
                g_wifi_quiet = 0;
                log_add("wifi SM: unload failed, giving up -> DONE (no insmod)");
                set_status("连接失败（驱动卸载超时）");
                snprintf(sm_final_status, sizeof(sm_final_status), "%s", "连接失败（驱动卸载超时）");
                TR(43, "wifi SM: unload failed, -> DONE");
                sm_result_ok = 0;
                pthread_mutex_lock(&g_lock); g_wifi_ok = 0; g_wifi_done = 1; pthread_mutex_unlock(&g_lock);
                TR(45, "wifi SM: state DONE (ui_poll shows the reason 2s, then auto-jumps)");
                sm_state = WIFI_SM_DONE;
                break;
            }
            sm_step = 5;
            break;
        }
        case 5:
            log_add("wifi SM: loading driver ...");
            run_cmd("insmod " KO_PATH "/cfg80211.ko 2>/dev/null; insmod " KO_PATH "/r8723bs.ko");
            run_cmd("ip link set wlan0 up; sleep 1");
            /* v1.9: same hardening as wifi_reset_driver -- never start
             * wpa_supplicant against a missing wlan0. One retry, then
             * fail loudly into OFF instead of hanging. */
            if (!file_exists("/sys/class/net/wlan0")) {
                if (sm_step_retry == 0) {
                    sm_step_retry = 1;
                    log_add("wifi SM: wlan0 missing after insmod, retrying once ...");
                    run_cmd("sleep 1; insmod " KO_PATH "/cfg80211.ko 2>/dev/null; insmod " KO_PATH "/r8723bs.ko; sleep 1");
                    run_cmd("ip link set wlan0 up; sleep 1");
                }
            }
            if (!file_exists("/sys/class/net/wlan0")) {
                log_add("wifi SM: wlan0 STILL missing, giving up -> OFF");
                set_status("连接失败");
                TR(43, "wifi SM: driver load failed, -> OFF");
                sm_result_ok = 0;
                pthread_mutex_lock(&g_lock); g_wifi_ok = 0; g_wifi_done = 1; pthread_mutex_unlock(&g_lock);
                g_wifi_quiet = 0;   /* v2.0.3: reset over (failed) -- lift the quiet window */
                sm_state = WIFI_SM_OFF; sm_step = 0; sm_step_retry = 0;
                break;
            }
            sm_step_retry = 0;
            sm_dhcp_tries = 0;   /* v1.9.3: fresh DHCP budget for this attempt */
            run_cmd("mkdir -p /var/run/wpa_supplicant");
            run_cmd("wpa_supplicant -B -i wlan0 -c " CONF_PATH);
            /* v2.0.2: the insmod above floods printk into fb0 via fbcon;
             * one full repaint on the next tick paints over it. */
            pthread_mutex_lock(&g_lock); g_need_repaint = 1; pthread_mutex_unlock(&g_lock);
            g_wifi_quiet = 0;   /* v2.0.3: driver is back up -- lift the quiet window */
            log_add("wifi: quiet window closed (driver back up)");
            sm_connect_deadline_ms = now_ms() + 10000;   /* 10s timeout */
            TR(41, "wifi SM: CONNECTING, deadline 10s");
            sm_state = WIFI_SM_CONNECTING; sm_step = 0;
            break;
        default: sm_step = 0; break;
        }
        break;

    case WIFI_SM_CONNECTING:
        if (sm_step == 0) {
            /* udhcpc: bounded (-n: exit if no lease, -q: quit after, -t 3).
             * Blocks this one tick only; deadline is checked right after. */
            run_cmd("udhcpc -i wlan0 -n -q -t 3");
            ensure_dns();
            sm_step = 1;
            break;
        }
        /* v1.9.3: the step-0 udhcpc runs right after wpa_supplicant
         * starts -- usually before association finishes, so it exits
         * with no lease and the poll below can never see an IP. If
         * wpa_state is already COMPLETED but there is still no IP,
         * run udhcpc again (max 2 extra tries). */
        if (sm_dhcp_tries < 2) {
            char st2[64] = "", ss2[64] = ""; int ip2 = 0;
            if (wifi_probe(st2, sizeof(st2), ss2, sizeof(ss2), &ip2) && !ip2) {
                sm_dhcp_tries++;
                log_add("wifi SM: COMPLETED but no IP, udhcpc again ...");
                run_cmd("udhcpc -i wlan0 -n -q -t 3");
                ensure_dns();
            }
        }
        /* poll once per tick: COMPLETED + IP? */
        if (wifi_is_connected()) {
            char cb[128]; snprintf(cb, sizeof(cb), "已连接 %s", g_wifi_ssid);
            set_status(cb);
            snprintf(sm_final_status, sizeof(sm_final_status), "%s", cb);
            log_add("wifi SM: connected");
            TR(42, "wifi SM: connected, -> NTP");
            sm_result_ok = 1;
            pthread_mutex_lock(&g_lock); g_wifi_ok = 1; g_wifi_done = 1; pthread_mutex_unlock(&g_lock);
            sm_state = WIFI_SM_NTP; sm_step = 0; sm_ntp_host = 0;
        } else if (now_ms() > sm_connect_deadline_ms) {
            char ssid[64];
            pthread_mutex_lock(&g_lock); snprintf(ssid, sizeof(ssid), "%s", g_wifi_ssid); pthread_mutex_unlock(&g_lock);
            char fb[256];
            snprintf(fb, sizeof(fb), "wifi SM: connect TIMEOUT (10s) ssid=%s", ssid);
            log_add(fb);
            /* v1.9.3: verdict line, same form as the menu connect path */
            char ls[64] = ""; int hip = 0;
            wifi_probe(ls, sizeof(ls), NULL, 0, &hip);
            char vb[256];
            snprintf(vb, sizeof(vb), "wifi SM verdict: ssid=%s wpa_state=%s has_ip=%d ok=0",
                     ssid, ls[0] ? ls : "(none)", hip);
            log_add(vb);
            set_status("连接超时");
            TR(43, "wifi SM: TIMEOUT 10s, -> OFF");
            sm_result_ok = 0;
            pthread_mutex_lock(&g_lock); g_wifi_ok = 0; g_wifi_done = 1; pthread_mutex_unlock(&g_lock);
            sm_state = WIFI_SM_OFF; sm_step = 0;
        }
        /* else: still within 10s, next tick polls again */
        break;

    case WIFI_SM_NTP: {
        /* Reuse the existing SNTP client (net.c sntp_once, hand-written UDP
         * DNS + NTP, no new code): one host per tick so a dead host costs
         * at most one tick's socket timeouts instead of freezing the UI. */
        static const char *hosts[] = {"ntp.aliyun.com", "pool.ntp.org", "cn.pool.ntp.org", NULL};
        if (!hosts[sm_ntp_host]) {
            log_add("ntp: all 3 hosts failed");
            pthread_mutex_lock(&g_lock); snprintf(g_ntp_status, sizeof(g_ntp_status), "NTP 同步失败：三个服务器都无响应"); pthread_mutex_unlock(&g_lock);
            /* v1.7: WiFi is connected, NTP failure does not turn it off */
            wifi_sm_finish_keep_on();
            break;
        }
        char buf[160];
        snprintf(buf, sizeof(buf), "ntp: trying %s", hosts[sm_ntp_host]);
        pthread_mutex_lock(&g_lock); snprintf(g_ntp_status, sizeof(g_ntp_status), "正在同步 %s ...", hosts[sm_ntp_host]); pthread_mutex_unlock(&g_lock);
        log_add(buf);
        time_t t;
        if (sntp_once(hosts[sm_ntp_host], &t) == 0) {
            struct timeval tv = {.tv_sec = t, .tv_usec = 0};
            if (settimeofday(&tv, NULL) == 0) {
                pthread_mutex_lock(&g_lock); snprintf(g_ntp_status, sizeof(g_ntp_status), "NTP 同步成功（%s）", hosts[sm_ntp_host]); pthread_mutex_unlock(&g_lock);
                log_add("ntp: sync ok");
            } else {
                pthread_mutex_lock(&g_lock); snprintf(g_ntp_status, sizeof(g_ntp_status), "NTP 收到时间但设置失败（需 root）"); pthread_mutex_unlock(&g_lock);
                log_add("ntp: settimeofday failed");
            }
            /* v1.7: connected -- keep WiFi ON, skip OFF entirely */
            wifi_sm_finish_keep_on();
        } else {
            log_add("ntp: timeout/fail");
            sm_ntp_host++;   /* next host next tick */
        }
        break;
    }

    case WIFI_SM_OFF:
        switch (sm_step) {
        case 0:
            log_add("wifi SM: turning wifi OFF ...");
            run_cmd("killall wpa_supplicant 2>/dev/null; rm -f /var/run/wpa_supplicant/wlan0");
            /* v2.0.3: quiet window for this unload too. */
            g_wifi_quiet = 1;
            log_add("wifi: quiet window open (driver reset starting)");
            sm_step = 1;
            break;
        case 1:
            run_cmd("ip link set wlan0 down 2>/dev/null");
            sm_step = 2;
            break;
        case 2:
            /* v2.0.3: bounded unload (was: synchronous rmmod -- same
             * wedge risk as the 2026-12-01 00:37 report). */
            log_add("wifi SM: unloading r8723bs ...");
            wifi_unload_begin();
            sm_step = 3;
            break;
        case 3: {
            int ur = wifi_unload_tick();
            if (ur == 0) break;   /* still unloading: next tick polls again */
            /* ur == 1 (unloaded) or -1 (timeout/failure): either way
             * land in DONE. On -1 the driver is left loaded + wlan0
             * down -- a defined state, and the serial log already
             * names the unload failure. */
            g_wifi_quiet = 0;
            log_add("wifi: quiet window closed");
            TR(44, "wifi SM: OFF done (unload rc=%d), ok=%d", ur, sm_result_ok);
            set_status(sm_final_status);
            /* v2.1: no menu button any more -- ui_poll_cb auto-jumps to
             * scr_time when it sees DONE + g_wifi_done. */
            TR(45, "wifi SM: state DONE (ui_poll shows the reason 2s, then auto-jumps)");
            sm_state = WIFI_SM_DONE;
            break;
        }
        default: sm_state = WIFI_SM_DONE; break;
        }
        break;

    default:
        sm_state = WIFI_SM_DONE;
        break;
    }
}
void *scan_thread(void *arg)
{
    (void)arg;
    /* v2.0.4 (user design 2026-12-01 02:00): SOFT reset FIRST, driver
     * reload only as fallback. The v1.9.2 "restart the module first"
     * rule is unchanged in intent (a clean state before scanning, and
     * this deliberately disconnects a live connection), but the reload
     * wedged the scan in rtw_ndev_uninit (board 2026-12-01 01:57:
     * rmmod 8s unload timeout) -- so the reload is no longer the
     * first step. */
    log_add("scan: soft reset before scan (no driver reload) ...");
    if (!wifi_soft_reset()) {
        log_add("scan: soft reset failed, falling back to driver reload ...");
        /* v2.0.3: a failed unload returns 0 -- do not scan against a
         * wedged driver. */
        if (!wifi_reset_driver()) {
            log_add("scan: module restart failed (unload timeout/failure), cannot scan");
            set_status("扫描失败：模块未起来");
            pthread_mutex_lock(&g_lock); g_worker_busy = 0; pthread_mutex_unlock(&g_lock);
            return NULL;
        }
    }
    if (!wifi_file_exists("/sys/class/net/wlan0")) {
        log_add("scan: wlan0 missing after module restart, cannot scan");
        set_status("扫描失败：模块未起来");
        pthread_mutex_lock(&g_lock); g_worker_busy = 0; pthread_mutex_unlock(&g_lock);
        return NULL;
    }
    /* v2.0.3: quiet-window backstop -- `iw scan` issues nl80211
     * commands to the driver; an `iw scan` in flight while rmmod runs
     * is the classic wedge for rtw_ndev_uninit (board 2026-12-01
     * 00:37). run_thread() already refuses to start this thread while
     * a reset is in progress, but if a reset started after the scan
     * thread did, abort here instead of scanning into the unload. */
    if (g_wifi_quiet) {
        log_add("scan: aborted, driver reset in progress (quiet window)");
        set_status("扫描失败：驱动重置中");
        pthread_mutex_lock(&g_lock); g_worker_busy = 0; pthread_mutex_unlock(&g_lock);
        return NULL;
    }
    log_add("scan: module restarted, wlan0 up, scanning ...");
    log_add("scan: iw dev wlan0 scan ...");
    wifi_shell("iw dev wlan0 scan > /tmp/wifi_scan.txt 2>/tmp/wifi_scan.err");
    FILE *f = fopen("/tmp/wifi_scan.txt", "r");
    pthread_mutex_lock(&g_lock); g_scan_n = 0; pthread_mutex_unlock(&g_lock);
    if (f) {
        char line[256];
        while (fgets(line, sizeof(line), f)) {
            char *p = strstr(line, "SSID: ");
            if (!p) continue;
            p += 6; p[strcspn(p, "\r\n")] = 0;
            if (!*p) continue;
            pthread_mutex_lock(&g_lock);
            int dup = 0; for (int i = 0; i < g_scan_n; i++) if (!strcmp(g_scan_list[i], p)) dup = 1;
            if (!dup && g_scan_n < 32) snprintf(g_scan_list[g_scan_n++], 64, "%s", p);
            pthread_mutex_unlock(&g_lock);
        }
        fclose(f);
    }
    char b[64]; pthread_mutex_lock(&g_lock); snprintf(b, sizeof(b), "scan: %d SSIDs found", g_scan_n); g_scan_done = 1; pthread_mutex_unlock(&g_lock);
    log_add(b);
    pthread_mutex_lock(&g_lock); g_worker_busy = 0; pthread_mutex_unlock(&g_lock);
    return NULL;
}
void *connect_new_thread(void *arg)
{
    (void)arg;
    char ssid[64], pass[128];
    pthread_mutex_lock(&g_lock); snprintf(ssid, sizeof(ssid), "%s", g_new_ssid); snprintf(pass, sizeof(pass), "%s", g_new_pass); pthread_mutex_unlock(&g_lock);
    char cmd[512], buf[256];
    snprintf(buf, sizeof(buf), "connecting to new ssid: %s", ssid); log_add(buf);
    set_status("正在连接");
    /* v1.5: wlan0 根本不存在时先干净复位再连（别对着一个没加载的驱动发命令）。 */
    if (!file_exists("/sys/class/net/wlan0")) {
        log_add("connect new: wlan0 missing, clean reset before connecting");
        /* v2.0.3: a failed unload returns 0 -- abort instead of
         * starting wpa_supplicant against a wedged driver. */
        if (!wifi_reset_driver()) {
            log_add("connect new: driver reset failed, aborting");
            set_status("连接失败（驱动卸载超时）");
            pthread_mutex_lock(&g_lock); g_wifi_done = 1; g_worker_busy = 0; pthread_mutex_unlock(&g_lock);
            return NULL;
        }
    }
    /* v1.9.2: TEMP conf -- the new SSID/password go into a temporary file
     * only (/tmp/wpa_supplicant_new.conf). wpa_supplicant runs against
     * THAT file; the boot conf /etc/wpa_supplicant.conf is NOT touched
     * until the connection actually succeeds (see below). If the attempt
     * fails, the old boot conf stays exactly as it was. */
    if (file_exists("/usr/sbin/wpa_passphrase") || file_exists("/usr/bin/wpa_passphrase"))
        snprintf(cmd, sizeof(cmd), "wpa_passphrase '%s' '%s' > /tmp/wpa_supplicant_new.conf 2>/dev/null", ssid, pass);
    else
        snprintf(cmd, sizeof(cmd), "printf 'network={\\n\\tssid=\"%s\"\\n\\tpsk=\"%s\"\\n}\\n' > /tmp/wpa_supplicant_new.conf", ssid, pass);
    run_cmd(cmd);
    run_cmd("sed -i '1i ctrl_interface=/var/run/wpa_supplicant' /tmp/wpa_supplicant_new.conf");
    /* v2.0.2: log the TARGET ssid at connect start (the wait lines
     * below show ssid= empty until COMPLETED -- without this line the
     * log never says which AP was attempted). */
    {
        char tb[256]; snprintf(tb, sizeof(tb), "connect new: target ssid=%s (TEMP conf /tmp/wpa_supplicant_new.conf, boot conf untouched)", ssid); log_add(tb);
    }
    run_cmd("killall wpa_supplicant 2>/dev/null; rm -f /var/run/wpa_supplicant/wlan0; sleep 1");
    /* v1.9.3: drop any stale lease from the previous network, or the
     * IP check below could pass on an address that belongs to the old
     * network while the new one is still associating. Then let the
     * interface settle for a moment before starting wpa_supplicant
     * (a driver reload needs a beat to come up). */
    run_cmd("ip addr flush dev wlan0 2>/dev/null; sleep 1");
    /* v2.0.2: the driver instance may still be the one that ran AP
     * mode. The AP switch's teardown only kills daemons -- it never
     * reloads the driver -- and a failed AP switch leaves it there
     * too. Board 2026-11-30 23:09: ChinaNet-b66b (which connects fine
     * from a clean managed-mode driver -- manual conf, COMPLETED on
     * ch 11, 2026-11-29) looped auth-ok / assoc-never right after
     * such a failed AP switch. So before starting wpa_supplicant for
     * a NEW connect, if the radio is coming out of AP mode or the
     * last mode switch ended in failure, force-restart the driver
     * first so the connect starts from a clean managed-mode driver.
     * (NOT the H3C/Tenda incompatibility: that AP was never involved
     * here. The scan path already resets before scanning, v1.9.2;
     * the restore path resets in wifi_connect_saved_inner, v1.5 --
     * this connect-new path was the gap.) */
    if (mode_sm_has_fail() || g_ap_on) {
        log_add("connect new: driver restarted after AP mode");
        /* v2.0.3: a failed unload returns 0 -- abort instead of
         * starting wpa_supplicant against a wedged driver. */
        if (!wifi_reset_driver()) {
            log_add("connect new: driver reset failed, aborting");
            set_status("连接失败（驱动卸载超时）");
            pthread_mutex_lock(&g_lock); g_wifi_done = 1; g_worker_busy = 0; pthread_mutex_unlock(&g_lock);
            return NULL;
        }
        mode_sm_clear_fail();   /* the stale-driver condition is resolved */
    }
    run_cmd("wpa_supplicant -B -i wlan0 -c /tmp/wpa_supplicant_new.conf");
    /* v1.9.3: poll up to 20s for COMPLETED+IP (was: sleep(2) + one
     * udhcpc + one check). The old code gave up while still
     * ASSOCIATING (board 2026-11-30: Tenda_540EE0 FAILED at
     * ASSOCIATING after ~2s) and then restored the saved network.
     * NOTE: Tenda_540EE0 is the H3C NX30PRO AP that has never
     * completed assoc with this old staging driver -- the longer wait
     * gives it a fair chance, it does NOT guarantee that AP; the log
     * below shows the full wait either way. */
    char last_state[64] = "";
    int ok = wait_wifi_connected(20, ssid, last_state, sizeof(last_state));
    char cur_ssid[64] = ""; int has_ip = 0;
    wifi_probe(NULL, 0, cur_ssid, sizeof(cur_ssid), &has_ip);
    char vb[256];
    snprintf(vb, sizeof(vb), "connect new verdict: ssid=%s wpa_state=%s has_ip=%d ok=%d",
             ssid, last_state[0] ? last_state : "(none)", has_ip, ok);
    log_add(vb);
    if (ok) {
        /* v1.9.2: success ONLY -- promote the temp conf to the boot conf,
         * so this network becomes the next-boot auto-connect network. */
        run_cmd("cp /tmp/wpa_supplicant_new.conf " CONF_PATH);
        run_cmd("rm -f /tmp/wpa_supplicant_new.conf");
        log_add("connect new: success, temp conf promoted to /etc/wpa_supplicant.conf");
        pthread_mutex_lock(&g_lock); snprintf(g_wifi_ssid, sizeof(g_wifi_ssid), "%s", ssid); g_wifi_ok = 1; pthread_mutex_unlock(&g_lock);
        char okb[128]; snprintf(okb, sizeof(okb), "已连接 %s", ssid); set_status(okb); log_add("new wifi connected, conf updated");
    } else {
        /* v1.9.2: failure -- the boot conf was never touched, so the old
         * network is still the saved one. Restore it (keeps the device
         * online). */
        char fb[256];
        snprintf(fb, sizeof(fb), "new wifi FAILED ssid=%s wpa_state=%s",
                 ssid, last_state[0] ? last_state : "(unknown)");
        log_add(fb);
        log_add("connect new: boot conf untouched, restoring saved network ...");
        run_cmd("rm -f /tmp/wpa_supplicant_new.conf");
        run_cmd("killall wpa_supplicant 2>/dev/null; sleep 1");
        int r = wifi_connect_saved_inner();
        log_add(r ? "connect new: old network restored" : "connect new: old network restore FAILED");
        /* v1.9.3: the final status must match the REAL final state.
         * v1.9.2 always wrote "连接 <new> 失败" here -- but when the
         * user picked the already-saved network (board 2026-11-30:
         * iPhone 13), the restore connects to that very network and
         * the device IS online on it, so "连接 iPhone 13 失败" was a
         * lie (random wallpaper download proved the link was up).
         * Re-probe the link and report what is actually true. */
        char final_state[64] = "", final_ssid[64] = "";
        int final_ip = 0;
        int final_ok = wifi_probe(final_state, sizeof(final_state), final_ssid, sizeof(final_ssid), &final_ip);
        final_ok = final_ok && final_ip;
        pthread_mutex_lock(&g_lock); g_wifi_ok = final_ok ? 1 : 0; pthread_mutex_unlock(&g_lock);
        (void)r;
        if (final_ok && !strcmp(final_ssid, ssid)) {
            char okb[128]; snprintf(okb, sizeof(okb), "已连接 %s", ssid); set_status(okb);
            log_add("connect new: restored network IS the picked one -- connected");
        } else if (final_ok && final_ssid[0]) {
            char fbs[192];
            snprintf(fbs, sizeof(fbs), "连接 %s 失败，已恢复 %s", ssid, final_ssid);
            set_status(fbs);
        } else {
            char fbs[128];
            snprintf(fbs, sizeof(fbs), "连接 %s 失败", ssid);
            set_status(fbs);
        }
    }
    pthread_mutex_lock(&g_lock); g_wifi_done = 1; g_worker_busy = 0; pthread_mutex_unlock(&g_lock);
    return NULL;
}
void *restart_wifi_thread(void *arg)
{
    (void)arg;
    /* v2.0.4 (user design 2026-12-01 02:00): "重启网络模块" is now a
     * SOFT reset first (kill wpa, down + flush + up, set managed, no
     * rmmod) and only if that fails a REAL driver restart (rmmod +
     * insmod, v1.9.2). The v1.9.2 semantics are unchanged: it does NOT
     * re-read /etc/wpa_supplicant.conf (re-reading a conf restarts
     * nothing) and it does NOT auto-reconnect. After a restart the
     * radio is up but unassociated: tap 扫描热点 (which soft-resets +
     * scans, see scan_thread) or pick a hotspot and 连接 to get back
     * online. Log which path was taken. */
    log_add("restart wifi module: soft reset first (kill wpa, down/flush/up, no driver reload) ...");
    if (!wifi_soft_reset()) {
        log_add("restart wifi module: soft reset failed, falling back to driver reload ...");
        /* v2.0.3: a failed unload returns 0 -- report it instead of
         * claiming success on a missing wlan0. */
        if (!wifi_reset_driver()) {
            log_add("restart wifi module: driver unload failed (timeout/failure)");
            set_status("模块重启失败（驱动卸载超时）");
            pthread_mutex_lock(&g_lock); g_wifi_ok = 0; g_wifi_done = 1; g_worker_busy = 0; pthread_mutex_unlock(&g_lock);
            return NULL;
        }
        log_add("restart wifi module: driver reload fallback done");
    } else {
        log_add("restart wifi module: soft reset done (no driver reload)");
    }
    if (wifi_file_exists("/sys/class/net/wlan0")) {
        log_add("restart wifi module: wlan0 is back, module restarted OK");
        set_status("网络模块已重启");
    } else {
        log_add("restart wifi module: wlan0 did NOT come back -- driver load failed");
        set_status("模块重启失败");
    }
    pthread_mutex_lock(&g_lock); g_wifi_ok = 0; g_wifi_done = 1; g_worker_busy = 0; pthread_mutex_unlock(&g_lock);
    return NULL;
}
