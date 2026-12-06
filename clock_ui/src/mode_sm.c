/* mode_sm.c -- v2.0.1: WiFi <-> AP mode switch, main-thread state machine.
 *
 * ROOT CAUSE (board report 2026-11-30 22:21, verified in code):
 * The v1.9/v2.0 AP switch ran in worker threads (ap_start_thread /
 * ap_stop_thread, wallpaper.c) that held the single shared g_worker_busy
 * flag for their whole run -- ap_start ~7s of blocking system() calls,
 * ap_stop = wifi_reset_driver (~7s) + wait_wifi_connected (up to 20s) +
 * a possible restore of the saved network (another ~27s). While any of
 * that ran, the scan / restart / connect buttons (ui_net.c) and the
 * upload buttons (ui_wp.c) all hit the same guard and silently returned
 * with a bare "正忙，请稍等". Three separate ways that became permanent:
 *   (a) run_thread() (common.c) set g_worker_busy=1 BEFORE pthread_create
 *       and never checked its return value -- a failed create left busy=1
 *       forever with no thread to clear it;
 *   (b) a wedged worker never returns: `iw dev wlan0 scan` on this flaky
 *       SDIO driver has board-proven hangs (2026-11-30 data-error storm),
 *       and the 20-30s connect chain has no timeout of its own -- while
 *       it runs, busy stays 1 and every button is dead;
 *   (c) even on the NORMAL path the on-screen label was never refreshed:
 *       worker threads never wrote g_wp_status, and ui_poll_cb only
 *       copied g_dl_status into it -- so a label set to "正忙，请稍等" by
 *       one refused tap stayed on screen after the thread had finished.
 * The user saw exactly that: stuck on "正忙，请稍等", scan/restart doing
 * nothing (log shows only touch coordinates, because the busy guard
 * returns before any log_add).
 *
 * FIX (this file): the switch is a main-thread state machine, one short
 * step per 200ms ui_poll tick (same pattern as the v1.6 boot WiFi SM):
 *   STOP_OLD -> RESET (driver force-restart, BOTH directions) ->
 *   AP: set IP -> hostapd -> dhcp/captive/wallpaper_server
 *   CLIENT: wpa_supplicant -> poll COMPLETED+IP (20s, v1.9.3 lesson)
 * The UI stays responsive between ticks; the status line is rewritten
 * from the live mode string every tick, so it can never show a stale
 * message; g_worker_busy is set at switch start and cleared on EVERY
 * terminal path (success, failure, watchdog abort). Watchdog: each
 * state has its own deadline (v2.0.2 -- the single 15s budget is gone,
 * see below); the client connect wait has its own 20s deadline
 * (v1.9.3: slow APs need the full 20s -- a 15s total would re-introduce
 * the "declared failed while still ASSOCIATING" bug). Worst case ~54s,
 * then abort.
 * Abort lands in a defined state: AP daemons stopped, driver loaded,
 * wlan0 up, no wpa_supplicant -- "radio up, unassociated" -- and the
 * buttons work again immediately.
 *
 * v2.0.2 (board report 2026-11-30 23:09, on v2.0.1): the AP switch died
 * in MS_AP_SERVICES with "mode switch verdict: target=AP ok=0
 * reason=切换超时（15s）" -- hostapd was up (AP-ENABLED, type AP check
 * passed), dhcp_server had started, and then the verdict. The 15s was
 * ONE global budget measured from ms_begin, but the steps before
 * MS_AP_SERVICES already burn ~12s of sleeps (STOP_OLD ~2s, RESET ~7s,
 * HOSTAPD 2s, dhcp 1s), so the watchdog fired at the top of the tick
 * BEFORE captive_portal / wallpaper_server ever ran -- the AP lived
 * only ~15s, which is why the phone never saw V3s-AP. Two more things
 * from the same report: (a) after the failed switch the wallpaper
 * screen kept showing the last step text ("正在切换到网页上传：
 * 启动上传服务…") because ui_poll only refreshed the label while
 * switching or in AP mode, never after a failure -- so tapping
 * 退出上传 (correctly refused: not in AP mode) looked like nothing
 * happened (no log line either); (b) the "启动上传服务" step was one
 * opaque block with no per-daemon result, so a missing captive_portal
 * binary or a stale wallpaper_server (port 8080 held) could not be
 * told apart from a hang. Fixes: per-state deadlines, the verdict
 * names the state it died in; MS_AP_SERVICES is split into logged
 * sub-steps with alive checks; captive_portal is optional (skip if
 * not installed); the failure text is shown on screen after a failed
 * switch; the exit-upload handler logs every refusal.
 *
 * v2.0.4 (phase 2, board 2026-12-01 01:57/02:00/02:02): NO driver
 * reload on the main switch path any more. AP->station, station->AP,
 * scan and restart-module all used to rmmod r8723bs and hit the 8s
 * unload timeout (rmmod stuck, likely D state in rtw_ndev_uninit) --
 * the switch never completed. Unload/reload is NOT required for mode
 * switching: the standard flow (Grok reference, user 2026-12-01
 * 02:02, FriendlyELEC turn-wifi-into-apmode does the same) is kill
 * old daemons -> wlan0 down -> flush addr -> wlan0 up -> start the
 * new daemon, and hostapd / wpa_supplicant set the interface mode
 * themselves on start -- `iw set type` is NOT in the main flow, only
 * as verify/fallback (see MS_SOFT / MS_AP_HOSTAPD / MS_CLIENT_START).
 * The rmmod hang is a bug in this staging driver's module-exit path
 * (waits forever for its cmd thread / pending station state, no
 * timeout); avoiding rmmod avoids the bug. The old reload path
 * (MS_RESET, v2.0.3 timeout + quiet window) is kept ONLY as a
 * fallback when the soft switch fails at any step. The quiet window
 * (g_wifi_quiet) is now opened at switch start (ms_begin) so probes
 * stay paused while the interface flaps, and lifted when the client
 * wait starts probing (MS_CLIENT_START) or on any terminal path; on
 * the soft path it is only a probe-pause (no rmmod runs), on the
 * reload fallback it is the v2.0.3 driver-reset guard.
 */
#include "mode_sm.h"
#include "wifi.h"
#include "wallpaper.h"
#include "dbg.h"

/* v2.0.2: PER-STATE deadlines, not one global budget. The v2.0.1
 * single 15s mechanical budget was eaten by the sleeps inside the
 * earlier steps (STOP_OLD ~2s, RESET ~7s, HOSTAPD 2s, dhcp 1s), so the
 * watchdog fired inside MS_AP_SERVICES before captive_portal /
 * wallpaper_server ran (board 2026-11-30 23:09). Each state now gets
 * its own budget, generous against the sleeps its steps contain, and
 * the watchdog verdict names the state it died in, e.g.
 * "切换超时：卡在 启动上传服务（20s）". The client connect wait is
 * NOT inside any of these -- it keeps its own 20s deadline. */
#define MODE_CONN_TIMEOUT_S  20

typedef enum {
    MS_IDLE = 0,
    MS_STOP_OLD,      /* kill AP daemons + wpa_supplicant */
    MS_SOFT,          /* v2.0.4: soft switch -- down + flush + up, NO rmmod */
    MS_RESET,         /* v2.0.4: driver force-restart, ONLY as fallback now */
    MS_AP_IP,         /* flush + add 192.168.10.1/24 */
    MS_AP_HOSTAPD,    /* hostapd -B, verify type AP */
    MS_AP_SERVICES,   /* dhcp_server, captive_portal, wallpaper_server */
    MS_CLIENT_START,  /* wpa_supplicant -B with saved conf */
    MS_CLIENT_WAIT    /* poll COMPLETED + IP, 20s deadline */
} ms_state_t;

typedef enum { MT_NONE = 0, MT_AP, MT_CLIENT } ms_target_t;

static ms_state_t ms_state = MS_IDLE;
static ms_target_t ms_target = MT_NONE;
static int ms_step = 0;          /* sub-step inside MS_RESET / MS_AP_SERVICES */
static long ms_state_deadline_ms = 0;   /* v2.0.2: deadline of the CURRENT state */
static int ms_state_budget_s = 0;       /* v2.0.2: its budget, quoted in the verdict */
static char ms_state_name[64] = "";     /* v2.0.2: its Chinese name, quoted in the verdict */
static long ms_conn_deadline_ms = 0;
static int ms_dhcp_tries = 0;
static char ms_ssid[64] = "";
static char ms_step_text[192] = "";   /* live "正在切换…" text */
static char ms_last_fail[192] = "";   /* last failure reason, kept until next switch */
/* v2.0.4: 1 = the soft switch already failed once and the reload
 * fallback has been used for this switch -- a second soft failure
 * must fail the switch, never loop back into a second reload. */
static int ms_fallback_used = 0;

/* Shell/probe/file/time indirection: production uses the real helpers;
 * host tests replace them via the setters below. */
static int (*ms_shell_fn)(const char *cmd) = run_cmd;
static int (*ms_probe_fn)(char *state, size_t nstate, char *ssid, size_t nssid, int *has_ip) = wifi_probe_pub;
static int (*ms_file_fn)(const char *path) = file_exists;
static long (*ms_now_fn)(void) = now_ms;
static int (*ms_saved_ssid_fn)(char *out, size_t n) = read_saved_ssid;
/* v2.0.3: is anything listening on UDP <port>? Production reads
 * /proc/net/udp (the dhcp_server binds INADDR_ANY:67); host tests
 * replace it via mode_sm_set_udp. */
static int ms_udp_listening_real(int port);
static int (*ms_udp_fn)(int port) = ms_udp_listening_real;
/* v2.0.3: which process owns the UDP <port> socket? Production parses
 * /proc/net/udp for the socket inode, then scans /proc/<pid>/fd for a
 * "socket:[<inode>]" link. Returns the owner pid (0 = nobody), and
 * copies its comm into comm_out. The inode is read FRESH on every
 * call -- board 2026-12-01 01:00: an inode from an earlier /proc/net/udp
 * snapshot (3422) belonged to nobody by the time it was grepped, because
 * the server had restarted and the inode changed. Host tests replace
 * this via mode_sm_set_udp_owner. */
static int ms_udp_owner_real(int port, char *comm_out, size_t comm_n);
static int (*ms_udp_owner_fn)(int port, char *comm, size_t comm_n) = ms_udp_owner_real;
static int ms_dhcp_ok = 0;   /* v2.0.3: dhcp_server verified listening on UDP 67 in this AP session */

void mode_sm_set_shell(int (*fn)(const char *cmd)) { ms_shell_fn = fn; }
void mode_sm_set_probe(int (*fn)(char *state, size_t nstate, char *ssid, size_t nssid, int *has_ip)) { ms_probe_fn = fn; }
void mode_sm_set_filecheck(int (*fn)(const char *path)) { ms_file_fn = fn; }
void mode_sm_set_now(long (*fn)(void)) { ms_now_fn = fn; }
void mode_sm_set_saved_ssid(int (*fn)(char *out, size_t n)) { ms_saved_ssid_fn = fn; }
void mode_sm_set_udp(int (*fn)(int port)) { ms_udp_fn = fn; }
void mode_sm_set_udp_owner(int (*fn)(int port, char *comm, size_t comm_n)) { ms_udp_owner_fn = fn; }

/* v2.0.3: parse /proc/net/udp for a socket bound to local UDP <port>.
 * The dhcp_server binds INADDR_ANY:67, so its line reads
 * "  0: 00000000:0043 00000000:0000 07 ...". Only the LOCAL address
 * field counts (a client socket's REMOTE port could also be 67). */
static int ms_udp_listening_real(int port)
{
    FILE *f = fopen("/proc/net/udp", "r");
    if (!f) return 0;
    char line[512];
    int found = 0;
    while (fgets(line, sizeof(line), f)) {
        unsigned int sl = 0;
        char local[64] = "";
        if (sscanf(line, "%u: %63s", &sl, local) != 2) continue;
        char *colon = strrchr(local, ':');
        if (!colon) continue;
        if ((int)strtoul(colon + 1, NULL, 16) == port) { found = 1; break; }
    }
    fclose(f);
    return found;
}

/* v2.0.3: the socket inode behind local UDP <port>, or 0 if nothing
 * is bound there. /proc/net/udp columns: sl local rem st tx:rx tr:tm
 * retrnsmt uid timeout inode ref pointer drops. */
static unsigned long ms_udp_inode_real(int port)
{
    FILE *f = fopen("/proc/net/udp", "r");
    if (!f) return 0;
    char line[512];
    unsigned long inode = 0;
    while (fgets(line, sizeof(line), f)) {
        unsigned int sl = 0, st = 0, tx = 0, rx = 0, tr = 0, tm = 0, retr = 0, uid = 0, timeout = 0;
        unsigned long ino = 0;
        char local[64] = "", rem[64] = "";
        if (sscanf(line, "%u: %63s %63s %x %x:%x %x:%x %x %u %u %lu",
                   &sl, local, rem, &st, &tx, &rx, &tr, &tm, &retr, &uid, &timeout, &ino) != 12) continue;
        char *colon = strrchr(local, ':');
        if (!colon) continue;
        if ((int)strtoul(colon + 1, NULL, 16) == port) { inode = ino; break; }
    }
    fclose(f);
    return inode;
}

/* v2.0.3: owner of the UDP <port> socket: parse /proc/net/udp fresh
 * for the inode, then scan /proc/<pid>/fd for "socket:[<inode>]".
 * Returns the pid (0 = no owner), comm in comm_out ("" if unknown).
 * Runs only during the AP switch (step 0 / step 1), never per tick,
 * so the /proc scan cost does not touch the UI loop. */
static int ms_udp_owner_real(int port, char *comm_out, size_t comm_n)
{
    if (comm_out && comm_n) comm_out[0] = 0;
    unsigned long ino = ms_udp_inode_real(port);
    if (!ino) return 0;
    char want[48];
    snprintf(want, sizeof(want), "socket:[%lu]", ino);
    DIR *proc = opendir("/proc");
    if (!proc) return 0;
    int owner = 0;
    struct dirent *de;
    while ((de = readdir(proc)) != NULL) {
        if (de->d_name[0] < '0' || de->d_name[0] > '9') continue;
        char fddir[80];
        /* pid is digits only (checked above); %.20s bounds it so the
         * 80-byte buffer provably cannot truncate (6+20+3 = 29) */
        snprintf(fddir, sizeof(fddir), "/proc/%.20s/fd", de->d_name);
        DIR *fd = opendir(fddir);
        if (!fd) continue;
        struct dirent *fde;
        while ((fde = readdir(fd)) != NULL) {
            if (fde->d_name[0] == '.') continue;
            char link[384], target[256];
            /* worst case per GCC: fddir 79 + '/' + name 255 = 335 < 384 */
            snprintf(link, sizeof(link), "%s/%.255s", fddir, fde->d_name);
            ssize_t n = readlink(link, target, sizeof(target) - 1);
            if (n > 0) {
                target[n] = 0;
                if (strcmp(target, want) == 0) { owner = atoi(de->d_name); break; }
            }
        }
        closedir(fd);
        if (owner) break;
    }
    closedir(proc);
    if (owner > 0 && comm_out && comm_n) {
        char commpath[80];
        snprintf(commpath, sizeof(commpath), "/proc/%d/comm", owner);
        FILE *cf = fopen(commpath, "r");
        if (cf) {
            if (fgets(comm_out, (int)comm_n, cf)) {
                size_t l = strlen(comm_out);
                if (l && comm_out[l - 1] == '\n') comm_out[l - 1] = 0;
            }
            fclose(cf);
        }
    }
    return owner;
}

/* ---- v2.0.3 DHCP lease watch (see mode_sm.h) ---- */
#define DHCPW_NOACK_MS 30000
static long dhcpw_offset = 0;
static char dhcpw_mac[18] = "", dhcpw_ip[16] = "";
static long dhcpw_first_offer_at = 0;   /* first OFFER of the current episode */
static int dhcpw_pending = 0;           /* an OFFER is out, no ACK yet */
static int dhcpw_noack_logged = 0;

void dhcp_lease_watch_reset(void)
{
    dhcpw_offset = 0;
    dhcpw_mac[0] = 0; dhcpw_ip[0] = 0;
    dhcpw_first_offer_at = 0;
    dhcpw_pending = 0;
    dhcpw_noack_logged = 0;
}

void dhcp_lease_watch_tick(long now, const char *logpath)
{
    if (!logpath || !logpath[0]) return;
    FILE *f = fopen(logpath, "r");
    if (!f) return;   /* old dhcp_server binary: no log file, stay silent */
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    if (size < dhcpw_offset) dhcpw_offset = 0;   /* file truncated / rotated */
    fseek(f, dhcpw_offset, SEEK_SET);
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        char *p;
        /* dhcp_server log lines: "[08:40:52] OFFER 192.168.10.20 to 42:21:f5:45:0e:d6"
         * and "[08:40:52] ACK 192.168.10.20 to 42:21:f5:45:0e:d6 (request, lease 3600s)". */
        if ((p = strstr(line, "] OFFER ")) != NULL) {
            char ip[16] = "", mac[18] = "";
            if (sscanf(p + 8, "%15s to %17s", ip, mac) == 2) {
                /* a repeat OFFER for the same phone extends the episode;
                 * a different phone/IP starts a new one. */
                if (!dhcpw_pending || strcmp(mac, dhcpw_mac) != 0 || strcmp(ip, dhcpw_ip) != 0) {
                    snprintf(dhcpw_mac, sizeof(dhcpw_mac), "%s", mac);
                    snprintf(dhcpw_ip, sizeof(dhcpw_ip), "%s", ip);
                    dhcpw_first_offer_at = now;
                    dhcpw_noack_logged = 0;
                }
                dhcpw_pending = 1;
            }
        } else if ((p = strstr(line, "] ACK ")) != NULL) {
            char ip[16] = "", mac[18] = "";
            if (sscanf(p + 6, "%15s to %17s", ip, mac) == 2) {
                char b[160];
                snprintf(b, sizeof(b), "mode: dhcp lease ACKed for %s -> %s", mac, ip);
                log_add(b);
                if (dhcpw_pending && strcmp(mac, dhcpw_mac) == 0 && strcmp(ip, dhcpw_ip) == 0) {
                    dhcpw_pending = 0;
                    dhcpw_noack_logged = 0;
                }
            }
        }
    }
    dhcpw_offset = ftell(f);
    fclose(f);
    /* OFFERs out but no ACK within 30s of the first OFFER: the phone is
     * not completing the handshake (OFFER lost on the way out, REQUEST
     * lost on the way in, or ACK lost on the way back). Log once per
     * episode and KEEP the AP up -- the phone may retry and succeed. */
    if (dhcpw_pending && !dhcpw_noack_logged && now - dhcpw_first_offer_at > DHCPW_NOACK_MS) {
        char b[192];
        snprintf(b, sizeof(b), "mode: dhcp OFFER sent but no ACK - phone not completing handshake (OFFER %s to %s, %lds, AP stays up)",
                 dhcpw_ip, dhcpw_mac, (now - dhcpw_first_offer_at) / 1000);
        log_add(b);
        dhcpw_noack_logged = 1;
    }
}

int mode_sm_active(void) { return ms_state != MS_IDLE; }
int mode_sm_is_ap(void) { return g_ap_on; }

/* v2.0.2: is a failure message pending (shown on screen until the user
 * dismisses it by tapping 退出上传 in client mode, or starts a new
 * switch)? ui_poll uses this to display the failure text once after a
 * failed switch -- v2.0.1 never showed it on screen at all. */
int mode_sm_has_fail(void) { return ms_last_fail[0] != 0; }
void mode_sm_clear_fail(void) { ms_last_fail[0] = 0; }

void mode_sm_status(char *buf, size_t n)
{
    if (ms_state != MS_IDLE) { snprintf(buf, n, "%s", ms_step_text); return; }
    if (ms_last_fail[0]) { snprintf(buf, n, "切换失败：%s", ms_last_fail); return; }
    if (g_ap_on) {
        /* v2.0.3: show the DHCP state (board 2026-12-01 00:27: the phone
         * joined V3s-AP but got APIPA 169.254.x -- the switch had
         * declared success while dhcp_server never answered). */
        if (ms_dhcp_ok) snprintf(buf, n, "当前：网页上传热点（V3s-AP），DHCP 运行中");
        else snprintf(buf, n, "当前：网页上传热点（V3s-AP），DHCP 未启动");
        return;
    }
    if (g_wifi_ok) {
        char ss[64];
        pthread_mutex_lock(&g_lock); snprintf(ss, sizeof(ss), "%s", g_wifi_ssid); pthread_mutex_unlock(&g_lock);
        if (ss[0]) snprintf(buf, n, "当前：WiFi客户端（已连接 %s）", ss);
        else snprintf(buf, n, "当前：WiFi客户端（已连接）");
        return;
    }
    snprintf(buf, n, "当前：WiFi客户端（未连接）");
}

static void ms_set_step(const char *fmt, const char *arg)
{
    if (arg) snprintf(ms_step_text, sizeof(ms_step_text), fmt, arg);
    else snprintf(ms_step_text, sizeof(ms_step_text), "%s", fmt);
    log_add(ms_step_text);
}

/* v2.0.2: enter a state with its own deadline + a Chinese name the
 * watchdog verdict can quote. step_fmt/arg are optional (some states
 * set their step text from their own sub-steps). */
static void ms_enter(ms_state_t st, int budget_s, const char *name, const char *step_fmt, const char *arg)
{
    ms_state = st;
    ms_state_budget_s = budget_s;
    snprintf(ms_state_name, sizeof(ms_state_name), "%s", name);
    ms_state_deadline_ms = ms_now_fn() + (long)budget_s * 1000;
    if (step_fmt) ms_set_step(step_fmt, arg);
}

/* v2.0.4: shared tail of MS_CLIENT_START -- arm the 20s connect
 * deadline (v1.9.3: udhcpc only after COMPLETED) and move to
 * MS_CLIENT_WAIT. The deadline is measured from HERE (after the
 * type verify / corrective round), not from switch start. */
static void ms_enter_client_wait(void)
{
    ms_conn_deadline_ms = ms_now_fn() + (long)MODE_CONN_TIMEOUT_S * 1000;
    ms_dhcp_tries = 0;
    ms_enter(MS_CLIENT_WAIT, MODE_CONN_TIMEOUT_S, "等待 WiFi 连接", NULL, NULL);
    ms_set_step("正在切换回 WiFi：正在连接 %s…", ms_ssid);
    ms_step = 0;
}

/* v2.0.2: is a daemon process alive? pidof exits 0 iff the name is
 * running (BusyBox pidof on the board; run_cmd returns the system()
 * wait status, 0 on exit 0). */
static int ms_proc_alive(const char *name)
{
    char cmd[96];
    snprintf(cmd, sizeof(cmd), "pidof %s >/dev/null 2>&1", name);
    return ms_shell_fn(cmd) == 0;
}

/* v2.13: STA-mode upload service. Called once on the g_wifi_ok 0->1
 * transition (ui_poll_cb): if wallpaper_server is not already running,
 * start it with the exact command the AP switch uses (step 3 above),
 * then verify it is alive. Uses ms_shell_fn / ms_proc_alive, so host
 * tests can inject the fake shell via mode_sm_set_shell. The AP flow
 * is untouched: entering AP still kills + restarts the server, leaving
 * AP still kills it, and the next 0->1 transition restarts it here. */
int mode_sm_ensure_wallpaper_server(void)
{
    if (ms_proc_alive("wallpaper_server")) return 1;
    ms_shell_fn("mkdir -p /data /www; wallpaper_server --root /www --port 8080 & sleep 1");
    int alive = ms_proc_alive("wallpaper_server");
    char b[128];
    snprintf(b, sizeof(b), "sta: wallpaper_server started, alive=%d", alive);
    log_add(b);
    return alive;
}

/* Terminal path: every exit goes through here (or ms_finish_ok) so
 * g_worker_busy can never be left set by a dead switch. */
static void ms_finish_fail(const char *reason)
{
    char vb[256];
    snprintf(vb, sizeof(vb), "mode switch verdict: target=%s ok=0 reason=%s",
             ms_target == MT_AP ? "AP" : "CLIENT", reason);
    log_add(vb);
    /* Defined abort state: AP daemons stopped, driver loaded, wlan0 up,
     * no wpa_supplicant -- radio up, unassociated. Best effort only. */
    ap_daemons_stop();
    ms_shell_fn("killall wpa_supplicant 2>/dev/null; rm -f /var/run/wpa_supplicant/wlan0");
    ms_shell_fn("ip link set wlan0 up 2>/dev/null");
    pthread_mutex_lock(&g_lock); g_ap_on = 0; g_wifi_ok = 0; pthread_mutex_unlock(&g_lock);
    ms_dhcp_ok = 0;
    g_wifi_quiet = 0;   /* v2.0.3: the reset is over (aborted) -- lift the quiet window */
    snprintf(ms_last_fail, sizeof(ms_last_fail), "%s（已停在 WiFi 客户端，未连接）", reason);
    worker_busy_set(0);
    /* v2.0.2: a switch (and its driver reload) lets kernel printk draw
     * into fb0 via fbcon -- force a full repaint so no kernel text
     * stays on screen (board 2026-11-30 23:09). UI thread here, safe. */
    if (lv_scr_act()) lv_obj_invalidate(lv_scr_act());
    ms_state = MS_IDLE; ms_target = MT_NONE; ms_step = 0;
}

static void ms_finish_ok(void)
{
    char vb[256];
    snprintf(vb, sizeof(vb), "mode switch verdict: target=%s ok=1",
             ms_target == MT_AP ? "AP" : "CLIENT");
    log_add(vb);
    ms_last_fail[0] = 0;
    if (ms_target == MT_CLIENT) ms_dhcp_ok = 0;   /* v2.0.3: back in client mode, no DHCP server */
    g_wifi_quiet = 0;   /* v2.0.3: defensive -- reset already cleared it */
    worker_busy_set(0);
    /* v2.0.2: full repaint, same reason as ms_finish_fail (fbcon
     * kernel text painted over the LVGL framebuffer). */
    if (lv_scr_act()) lv_obj_invalidate(lv_scr_act());
    ms_state = MS_IDLE; ms_target = MT_NONE; ms_step = 0;
}

/* v2.0.4: the soft switch failed at some step. Fall back to the
 * v2.0.3 driver reload (MS_RESET) exactly ONCE for this switch; a
 * second soft failure (e.g. the type is still wrong after the
 * reload) fails the switch outright -- never loop reloads. The
 * quiet window is (re-)opened for the reload: MS_CLIENT_START may
 * already have lifted it before the type-verify failure. */
static void ms_soft_fail(const char *reason)
{
    if (!ms_fallback_used) {
        char b[256];
        snprintf(b, sizeof(b), "mode: soft switch failed (%s), falling back to driver reload", reason);
        log_add(b);
        ms_fallback_used = 1;
        g_wifi_quiet = 1;   /* reload guard (v2.0.3) */
        log_add("wifi: quiet window open (driver reset starting)");
        ms_enter(MS_RESET, 40, "重启驱动", NULL, NULL);
        ms_step = 0;
        return;
    }
    ms_finish_fail(reason);
}

/* Common start guard: refuse with a visible reason instead of starting
 * a second switch / fighting another worker / racing the boot SM. */
static int ms_can_start(void)
{
    if (ms_state != MS_IDLE) {
        snprintf(ms_step_text, sizeof(ms_step_text), "正在切换，请稍候");
        return 0;
    }
    pthread_mutex_lock(&g_lock);
    int busy = g_worker_busy;
    pthread_mutex_unlock(&g_lock);
    if (busy) {
        snprintf(ms_step_text, sizeof(ms_step_text), "后台任务进行中（扫描/连接/下载），请稍等");
        return 0;
    }
    if (wifi_sm_active()) {
        snprintf(ms_step_text, sizeof(ms_step_text), "开机联网进行中，请稍候");
        return 0;
    }
    return 1;
}

static void ms_begin(ms_target_t target)
{
    ms_target = target;
    ms_step = 0;
    ms_last_fail[0] = 0;
    ms_dhcp_ok = 0;
    ms_fallback_used = 0;   /* v2.0.4: one reload fallback per switch, at most */
    worker_busy_set(1);
    /* v2.0.4: quiet window opens at switch start, not at MS_RESET any
     * more -- probes (wpa_cli / iw) stay paused while the interface
     * flaps (a concurrent `iw scan` during a type change can wedge
     * the same way). On the soft path this is only a probe-pause (no
     * rmmod runs); on the reload fallback it is the v2.0.3
     * driver-reset guard. Lifted in MS_CLIENT_START (probing resumes
     * for the connect wait) and on every terminal path. */
    g_wifi_quiet = 1;
    log_add("wifi: quiet window open (mode switch starting)");
    /* v2.0.2: per-state deadline -- STOP_OLD gets 8s of its own (the
     * old single 15s budget is gone). */
    if (target == MT_AP)
        ms_enter(MS_STOP_OLD, 8, "停止旧服务", "正在切换到网页上传：停止旧服务…", NULL);
    else
        ms_enter(MS_STOP_OLD, 8, "停止旧服务", "正在切换回 WiFi：停止热点…", NULL);
}

int mode_sm_start_ap(void)
{
    if (!ms_can_start()) return 0;
    log_add("mode switch: client -> AP (web upload)");
    ms_begin(MT_AP);
    return 1;
}

int mode_sm_start_client(void)
{
    if (!ms_can_start()) return 0;
    log_add("mode switch: AP -> client (wifi)");
    ms_begin(MT_CLIENT);
    return 1;
}

/* One driver force-restart step per tick. Same command strings as
 * wifi_reset_driver() (v1.5/v1.9, board-proven), split across ticks.
 * Returns 1 when the reset is done, 0 to call again next tick,
 * -1 on failure (reason already in ms_last_fail via ms_finish_fail).
 * v2.0.3 (board 2026-12-01 00:37): the old step 1 ran
 * `rmmod r8723bs; rmmod cfg80211; sleep 2` SYNCHRONOUSLY via system()
 * on the UI thread. The 8723BS staging driver's module-exit path
 * (rtw_ndev_uninit) can block waiting for its cmd thread / an
 * in-progress scan / SDIO responses, and if the SDIO bus is wedged
 * that wait has no timeout -- while system() blocks inside rmmod, NO
 * poll tick runs at all, so even the per-state watchdog cannot fire
 * and the whole UI stalls indefinitely (the board log stuck at
 * "RTL8723BS: module exit start / rtw_ndev_uninit(wlan0)").
 * Now rmmod runs in the BACKGROUND (`rmmod ... &`, returns at once)
 * and the tick polls /sys/module for disappearance with a deadline
 * (r8723bs 8s, cfg80211 5s, one retry each). A stuck unload fails the
 * step with a NAMED verdict ("驱动卸载超时") instead of hanging the
 * app; the UI stays responsive the whole time (ticks keep running).
 * The quiet window (g_wifi_quiet, set when entering MS_RESET) keeps
 * any new wifi command from reaching the driver while the unload runs
 * -- see common.h. */
#define RMMOD_R8723BS_TIMEOUT_MS 8000
#define RMMOD_CFG_TIMEOUT_MS     5000
static long ms_rmmod_deadline_ms = 0;   /* deadline of the current background rmmod */
static int ms_rmmod_retried = 0;        /* 1 = this module's one retry already used */

/* Is a `rmmod` process still running? (A rmmod stuck in the driver's
 * module-exit waits in D state -- unkillable, only a power cycle
 * clears it. pidof is the observable proxy.) */
static int ms_rmmod_still_running(void)
{
    return ms_shell_fn("pidof rmmod >/dev/null 2>&1") == 0;
}

static int ms_reset_tick(void)
{
    switch (ms_step) {
    case 0:   /* wlan0 down + flush stale lease */
        ms_set_step("正在切换：关闭旧接口…", NULL);
        ms_shell_fn("ip link set wlan0 down 2>/dev/null; ip addr flush dev wlan0 2>/dev/null; sleep 1");
        ms_step = 1;
        return 0;
    case 1:   /* launch background rmmod r8723bs (returns at once) */
        ms_set_step("正在切换：卸载驱动…", NULL);
        log_add("mode switch reset: rmmod r8723bs started (background, 8s deadline)");
        ms_shell_fn("rmmod r8723bs 2>/dev/null &");
        ms_rmmod_deadline_ms = ms_now_fn() + RMMOD_R8723BS_TIMEOUT_MS;
        ms_rmmod_retried = 0;
        ms_step = 2;
        return 0;
    case 2:   /* poll: is r8723bs gone yet? */
        if (!ms_file_fn("/sys/module/r8723bs")) {
            log_add("mode: rmmod r8723bs rc=0 still loaded=0");
            ms_shell_fn("rmmod cfg80211 2>/dev/null &");
            log_add("mode switch reset: rmmod cfg80211 started (background, 5s deadline)");
            ms_rmmod_deadline_ms = ms_now_fn() + RMMOD_CFG_TIMEOUT_MS;
            ms_rmmod_retried = 0;
            ms_step = 3;
            return 0;
        }
        if (ms_now_fn() > ms_rmmod_deadline_ms) {
            if (ms_rmmod_still_running()) {
                log_add("mode: rmmod r8723bs rc=timeout still loaded=1 (rmmod process still alive, likely D state)");
                ms_finish_fail("驱动卸载超时（rmmod r8723bs 卡住，可能处于 D 状态，只能断电重启）");
                return -1;
            }
            if (!ms_rmmod_retried) {
                ms_rmmod_retried = 1;
                log_add("mode switch reset: rmmod r8723bs incomplete, retrying once ...");
                ms_shell_fn("rmmod r8723bs 2>/dev/null &");
                ms_rmmod_deadline_ms = ms_now_fn() + RMMOD_R8723BS_TIMEOUT_MS;
                return 0;
            }
            log_add("mode: rmmod r8723bs rc=1 still loaded=1");
            ms_finish_fail("驱动卸载失败（r8723bs 仍在）");
            return -1;
        }
        return 0;   /* still inside the deadline: next tick polls again */
    case 3:   /* poll: is cfg80211 gone yet? */
        if (!ms_file_fn("/sys/module/cfg80211")) {
            log_add("mode: rmmod cfg80211 rc=0 still loaded=0");
            ms_step = 4;
            return 0;
        }
        if (ms_now_fn() > ms_rmmod_deadline_ms) {
            if (ms_rmmod_still_running()) {
                log_add("mode: rmmod cfg80211 rc=timeout still loaded=1 (rmmod process still alive, likely D state)");
                ms_finish_fail("驱动卸载超时（rmmod cfg80211 卡住，可能处于 D 状态，只能断电重启）");
                return -1;
            }
            if (!ms_rmmod_retried) {
                ms_rmmod_retried = 1;
                log_add("mode switch reset: rmmod cfg80211 incomplete, retrying once ...");
                ms_shell_fn("rmmod cfg80211 2>/dev/null &");
                ms_rmmod_deadline_ms = ms_now_fn() + RMMOD_CFG_TIMEOUT_MS;
                return 0;
            }
            log_add("mode: rmmod cfg80211 rc=1 still loaded=1");
            ms_finish_fail("驱动卸载失败（cfg80211 仍在）");
            return -1;
        }
        return 0;   /* still inside the deadline: next tick polls again */
    case 4:   /* insmod + wlan0 up, verify, one retry */
        ms_set_step("正在切换：重新加载驱动…", NULL);
        ms_shell_fn("insmod " KO_PATH "/cfg80211.ko 2>/dev/null; insmod " KO_PATH "/r8723bs.ko; sleep 2");
        ms_shell_fn("ip link set wlan0 up; sleep 1");
        if (!ms_file_fn("/sys/class/net/wlan0")) {
            log_add("mode switch reset: wlan0 missing after insmod, retrying once ...");
            ms_shell_fn("sleep 1; insmod " KO_PATH "/cfg80211.ko 2>/dev/null; insmod " KO_PATH "/r8723bs.ko; sleep 2");
            ms_shell_fn("ip link set wlan0 up; sleep 1");
            if (!ms_file_fn("/sys/class/net/wlan0")) {
                ms_finish_fail("驱动加载失败，wlan0 未出现");
                return -1;
            }
        }
        ms_step = 0;
        return 1;
    default:
        ms_step = 0;
        return 0;
    }
}

void mode_sm_tick(void)
{
    if (ms_state == MS_IDLE) return;

    /* v2.0.2: PER-STATE watchdog. The client connect wait is excluded
     * -- it has its own 20s deadline (v1.9.3). Every other state has
     * its own budget set by ms_enter(); the verdict names the state
     * it died in, so the board log shows WHERE the switch wedged. */
    if (ms_state != MS_CLIENT_WAIT && ms_now_fn() > ms_state_deadline_ms) {
        char reason[256];
        snprintf(reason, sizeof(reason), "切换超时：卡在 %s（%ds）", ms_state_name, ms_state_budget_s);
        ms_finish_fail(reason);
        return;
    }

    switch (ms_state) {
    case MS_STOP_OLD:
        /* v2.0.3 (user question 2026-12-01 00:40): is the order the same
         * as safe_reboot.sh? YES -- and it is now verified, not assumed:
         * safe_reboot kills wpa_supplicant/hostapd/dhcp/wallpaper/udhcpc,
         * removes both socket files, sleeps, brings wlan0 down, then
         * rmmmods. The old STOP_OLD missed TWO of those steps: it never
         * killed udhcpc, and it never removed /var/run/hostapd/wlan0.
         * Both are fixed below. The REAL difference vs safe_reboot is
         * not the order -- it is that safe_reboot kills the APP first,
         * so nothing can touch the driver while rmmod runs, while the
         * in-app switch keeps the app alive. That is what the quiet
         * window (g_wifi_quiet, set on entering MS_RESET) + the
         * STOP_OLD verify below address: nothing may issue a wifi
         * command during the reset, and no daemon / scan may still be
         * holding the interface when rmmod starts.
         * Sub-steps (one per tick): 0 = kill everything + sleep 1;
         * 1 = verify all dead via pidof (an `iw` scan still in flight
         * is a driver-blocker: the 90s busy-watchdog can force-clear
         * busy while a scan is wedged in `iw scan`, and a switch
         * started after that would rmmod into the scan); if a blocker
         * survives, killall -9 + sleep 1 and re-verify in step 2;
         * still alive after that = fail the switch with a named
         * verdict instead of rmmoding into a hang. */
        switch (ms_step) {
        case 0:
            ap_daemons_stop();
            ms_shell_fn("killall wpa_supplicant hostapd udhcpc 2>/dev/null; rm -f /var/run/wpa_supplicant/wlan0 /var/run/hostapd/wlan0; sleep 1");
            ms_step = 1;
            break;
        case 1:
        case 2: {
            int wpa = ms_proc_alive("wpa_supplicant");
            int hapd = ms_proc_alive("hostapd");
            int udh = ms_proc_alive("udhcpc");
            int dhcp = ms_proc_alive("dhcp_server");
            int www = ms_proc_alive("wallpaper_server");
            int cap = ms_proc_alive("captive_portal");
            int iw = ms_proc_alive("iw");
            char b[256];
            snprintf(b, sizeof(b), "mode: procs after kill: wpa=%d hostapd=%d udhcpc=%d dhcp=%d www=%d captive=%d iw=%d",
                     wpa, hapd, udh, dhcp, www, cap, iw);
            log_add(b);
            if (wpa || hapd || udh || iw) {
                if (ms_step == 1) {
                    log_add("mode: driver-blocker still alive, killall -9 + retry ...");
                    ms_shell_fn("killall -9 wpa_supplicant hostapd udhcpc iw 2>/dev/null; sleep 1");
                    ms_step = 2;
                } else {
                    char rb[256];
                    snprintf(rb, sizeof(rb), "后台进程未退出（wpa=%d hostapd=%d udhcpc=%d iw=%d），驱动不能安全卸载",
                             wpa, hapd, udh, iw);
                    ms_finish_fail(rb);
                }
                break;
            }
            if (dhcp || www || cap)
                log_add("mode: an AP daemon survived the kill (does not hold the driver), continuing");
            /* v2.0.4: the quiet window is already open (ms_begin) --
             * nothing to set here. The next state is the SOFT switch,
             * not the driver reload: down + flush + up, driver stays
             * loaded. The reload (MS_RESET) is only the fallback when
             * the soft switch fails (ms_soft_fail). */
            if (ms_target == MT_AP)
                ms_enter(MS_SOFT, 10, "软切换", "正在切换到网页上传：软切换（不卸载驱动）…", NULL);
            else
                ms_enter(MS_SOFT, 10, "软切换", "正在切换回 WiFi：软切换（不卸载驱动）…", NULL);
            ms_step = 0;
            break;
        }
        default:
            ms_step = 0;
            break;
        }
        break;

    case MS_SOFT:
        /* v2.0.4: the soft switch (Grok reference, user 2026-12-01
         * 02:02): down + flush + up, driver stays loaded. hostapd /
         * wpa_supplicant set the interface mode themselves when they
         * start (MS_AP_HOSTAPD / MS_CLIENT_START verify it with
         * `iw dev wlan0 info`); `iw set type` is NOT used here. Two
         * short steps, one per tick. */
        switch (ms_step) {
        case 0:
            ms_shell_fn("ip link set wlan0 down 2>/dev/null; ip addr flush dev wlan0 2>/dev/null; sleep 1");
            log_add("mode: soft switch: interface down + flushed (no driver reload)");
            ms_step = 1;
            break;
        case 1:
            ms_shell_fn("ip link set wlan0 up; sleep 1");
            if (!ms_file_fn("/sys/class/net/wlan0")) {
                ms_soft_fail("wlan0 未出现（软切换）");
                break;
            }
            log_add("mode: soft switch: interface up, driver still loaded");
            if (ms_target == MT_AP) {
                ms_enter(MS_AP_IP, 5, "设置热点地址", "正在切换到网页上传：设置热点地址…", NULL);
            } else {
                ms_enter(MS_CLIENT_START, 15, "启动 WiFi 连接", NULL, NULL);
            }
            ms_step = 0;
            break;
        default:
            ms_step = 0;
            break;
        }
        break;

    case MS_RESET: {
        int r = ms_reset_tick();
        if (r == 1) {
            /* v2.0.4: this state is now ONLY the fallback (entered from
             * ms_soft_fail). The v2.0.1 "driver force-restart on EVERY
             * switch" rule is gone -- it wedged the switch in
             * rtw_ndev_uninit (board 2026-12-01 01:57). */
            if (ms_fallback_used) log_add("mode switch: driver reload fallback done, continuing with mode daemons");
            else log_add("mode switch: driver force-restarted");
            g_wifi_quiet = 0;   /* v2.0.3: driver is back up -- lift the quiet window */
            log_add("wifi: quiet window closed (driver back up)");
            if (ms_target == MT_AP) {
                ms_enter(MS_AP_IP, 5, "设置热点地址", "正在切换到网页上传：设置热点地址…", NULL);
            } else {
                ms_enter(MS_CLIENT_START, 15, "启动 WiFi 连接", NULL, NULL);
            }
        }
        /* r == 0: next tick continues; r == -1: ms_finish_fail ran. */
        break;
    }

    case MS_AP_IP:
        /* v2.0.3: set the broadcast explicitly. Board proof 2026-12-01
         * 01:27: `ip addr show wlan0` gave `inet 192.168.10.1/24 scope
         * global wlan0` with NO brd -- IFA_BROADCAST is 0.0.0.0, so
         * `ip addr add 192.168.10.1/24 dev wlan0` (BusyBox ip + kernel
         * 5.2.0) does NOT auto-set the broadcast address. With no
         * broadcast route the kernel ARPs for 192.168.10.255, gets no
         * answer, and silently drops the queued OFFER -- that alone
         * explains OFFER-logged-but-never-received. This explicit
         * broadcast is the primary interface fix; the unicast
         * dhcp_server bypasses broadcast entirely. */
        ms_shell_fn("ip addr flush dev wlan0 2>/dev/null; ip addr add 192.168.10.1/24 broadcast 192.168.10.255 dev wlan0");
        ms_enter(MS_AP_HOSTAPD, 15, "启动热点", "正在切换到网页上传：启动热点…", NULL);
        break;

    case MS_AP_HOSTAPD:
        /* v2.0.4: hostapd sets AP mode itself on start (Grok
         * reference) -- the verify below only checks it did. If it
         * did not, ONE corrective round (kill hostapd, down,
         * `iw set type __ap`, up, re-add addr, hostapd again) runs
         * before giving up to the reload fallback. Budget 15s (was
         * 8s): the corrective round holds ~5s of sleeps. */
        switch (ms_step) {
        case 0:
            ms_shell_fn("hostapd -B " HOSTAPD_CONF "; sleep 2");
            /* Verify the interface really came up in AP mode -- the old
             * thread never checked and reported success regardless. */
            if (ms_shell_fn("iw dev wlan0 info 2>/dev/null | grep -q \"type AP\"") != 0) {
                log_add("mode: hostapd up but type is not AP, trying iw set type __ap ...");
                ms_step = 1;
                break;
            }
            log_add("mode: type now AP");
            ms_enter(MS_AP_SERVICES, 20, "启动上传服务", "正在切换到网页上传：启动上传服务…", NULL);
            ms_step = 0;
            break;
        case 1:
            ms_shell_fn("killall hostapd 2>/dev/null; rm -f /var/run/hostapd/wlan0; sleep 1");
            ms_shell_fn("ip link set wlan0 down 2>/dev/null; iw dev wlan0 set type __ap 2>/dev/null; ip link set wlan0 up; sleep 1");
            ms_shell_fn("ip addr flush dev wlan0 2>/dev/null; ip addr add 192.168.10.1/24 broadcast 192.168.10.255 dev wlan0");
            ms_shell_fn("hostapd -B " HOSTAPD_CONF "; sleep 2");
            ms_step = 2;
            break;
        case 2:
            if (ms_shell_fn("iw dev wlan0 info 2>/dev/null | grep -q \"type AP\"") != 0) {
                ms_soft_fail("hostapd 未能置成 AP 模式");
                break;
            }
            log_add("mode: type now AP (after iw set type __ap)");
            ms_enter(MS_AP_SERVICES, 20, "启动上传服务", "正在切换到网页上传：启动上传服务…", NULL);
            ms_step = 0;
            break;
        default:
            ms_step = 0;
            break;
        }
        break;

    case MS_AP_SERVICES:
        /* v2.0.2: split into individually logged sub-steps, each with
         * its own result line ("mode: <step> -> <rc> alive=<0/1>"), so
         * the board log shows exactly which daemon the switch died
         * in. v2.0.1 ran all three starts as one opaque block and the
         * 15s watchdog fired before any of them was even attempted.
         * captive_portal is OPTIONAL (user confirmed 2026-11-30 23:13
         * it IS installed on the board, so a missing binary was NOT
         * the cause of the 23:09 hang -- but the tolerance stays: the
         * AP + DHCP + wallpaper_server are enough for web upload, and
         * a missing optional daemon must never fail the whole switch).
         * A stale wallpaper_server holding port 8080 is killed first,
         * or the new start fails silently. */
        switch (ms_step) {
        case 0:   /* kill stale upload daemons first */
            {
                /* v2.0.3: log it if a stale dhcp_server was actually
                 * there -- a stale instance holds UDP 67 (SO_REUSEADDR
                 * lets the new one bind too, but the old one may still
                 * be the one answering). */
                if (ms_proc_alive("dhcp_server")) log_add("mode: stale dhcp_server found, killed");
                /* v2.0.3 (board 2026-12-01 00:58, two phones APIPA):
                 * /proc/net/udp showed 00000000:0043 state 07 while
                 * `ps` showed NO dhcp_server -- a stale socket held
                 * UDP 67, so every new dhcp_server failed bind
                 * (EADDRINUSE) and exited at once, while "dhcp_server
                 * & sleep 1" still returned 0. Find the holder by its
                 * socket inode (fresh read, every time) and kill it
                 * BEFORE starting. If it survives, step 1's owner check
                 * will catch it and the verdict will name it. */
                {
                    char hcomm[64] = "";
                    int holder = ms_udp_owner_fn(67, hcomm, sizeof(hcomm));
                    if (holder > 0) {
                        char b[192];
                        snprintf(b, sizeof(b), "mode: UDP 67 held by pid=%d (%s), killing", holder, hcomm);
                        log_add(b);
                        char kb[96];
                        snprintf(kb, sizeof(kb), "kill %d 2>/dev/null; sleep 1", holder);
                        ms_shell_fn(kb);
                        holder = ms_udp_owner_fn(67, hcomm, sizeof(hcomm));
                        if (holder > 0) log_add("mode: UDP 67 still held after kill, start will likely fail");
                    }
                }
                int rc = ms_shell_fn("killall dhcp_server wallpaper_server captive_portal 2>/dev/null; sleep 1");
                char b[160]; snprintf(b, sizeof(b), "mode: kill stale upload daemons -> %d", rc); log_add(b);
            }
            ms_step = 1;
            ms_set_step("正在切换到网页上传：启动 DHCP…", NULL);
            break;
        case 1:   /* dhcp_server: alive AND listening on UDP 67 AND owned by it, retry once */
            {
                /* v2.0.3 (board 2026-12-01 00:27/00:52/00:58): two phones
                 * got APIPA 169.254.x on v2.0.2. pidof only proves the
                 * process exists, not that it is listening: a live-but-
                 * deaf server (stale instance holding port 67, or one
                 * that died after the 1s check) passes pidof. Now verify
                 * the UDP 67 bind via /proc/net/udp AND that the socket
                 * owner is a dhcp_server process; if either fails, kill
                 * + start once more; if it still fails, the verdict
                 * NAMES it instead of declaring the AP switch a
                 * success. A missing completed lease is NOT a switch
                 * failure (board 2026-12-01 01:00: the server OFFERed
                 * 192.168.10.20 but the phone never ACKed -- the
                 * handshake stalls in the AP data path, the server is
                 * fine); that is watched separately by
                 * dhcp_lease_watch_tick() while the AP stays up. */
                int alive = 0, listening = 0, owner_ok = 0, rc = 0;
                for (int attempt = 0; attempt < 2 && !(alive && listening && owner_ok); attempt++) {
                    rc = ms_shell_fn("dhcp_server & sleep 1");
                    alive = ms_proc_alive("dhcp_server");
                    listening = ms_udp_fn(67);
                    int owner = 0;
                    char ocomm[64] = "";
                    if (listening) {
                        owner = ms_udp_owner_fn(67, ocomm, sizeof(ocomm));
                        /* Step 0 killed every stale dhcp_server, so any
                         * live dhcp_server owning the port is ours. A
                         * foreign owner (comm != dhcp_server) is the
                         * stale-holder case from 00:58. */
                        owner_ok = (owner > 0 && strcmp(ocomm, "dhcp_server") == 0);
                    }
                    char b[256];
                    snprintf(b, sizeof(b), "mode: dhcp_server attempt %d -> %d alive=%d listening=%d owner=%d (%s)",
                             attempt + 1, rc, alive, listening, owner, ocomm);
                    log_add(b);
                    if (!(alive && listening && owner_ok)) {
                        if (listening && !owner_ok && owner > 0) {
                            /* a foreign process holds the port: kill the
                             * holder, not our server, then retry. */
                            char kb[192];
                            snprintf(kb, sizeof(kb), "mode: UDP 67 held by pid=%d (%s), killing for retry", owner, ocomm);
                            log_add(kb);
                            snprintf(kb, sizeof(kb), "kill %d 2>/dev/null; sleep 1", owner);
                            ms_shell_fn(kb);
                        }
                        ms_shell_fn("killall dhcp_server 2>/dev/null; sleep 1");
                        log_add("mode: dhcp_server not verified, killed for retry");
                    }
                }
                if (!(alive && listening && owner_ok)) {
                    if (listening) ms_finish_fail("DHCP 端口被占（UDP 67 被旧进程占用）");
                    else ms_finish_fail("DHCP 未起来");
                    break;
                }
                ms_dhcp_ok = 1;
                dhcp_lease_watch_reset();   /* watch this AP session's handshakes from a clean slate */
            }
            ms_step = 2;
            ms_set_step("正在切换到网页上传：启动上传门户…", NULL);
            break;
        case 2:   /* captive_portal: optional, skip if not installed */
            if (!ms_file_fn("/usr/sbin/captive_portal") && !ms_file_fn("/usr/bin/captive_portal")) {
                log_add("mode: captive_portal 未安装，跳过（不影响上传）");
            } else {
                int rc = ms_shell_fn("captive_portal & sleep 1");
                int alive = ms_proc_alive("captive_portal");
                char b[192]; snprintf(b, sizeof(b), "mode: captive_portal -> %d alive=%d", rc, alive); log_add(b);
                if (!alive) log_add("mode: captive_portal 启动失败，已跳过（不影响上传）");
            }
            ms_step = 3;
            ms_set_step("正在切换到网页上传：启动上传服务…", NULL);
            break;
        case 3:   /* wallpaper_server -- the actual upload endpoint */
            {
                int rc = ms_shell_fn("mkdir -p /data /www; wallpaper_server --root /www --port 8080 & sleep 1");
                int alive = ms_proc_alive("wallpaper_server");
                char b[192]; snprintf(b, sizeof(b), "mode: wallpaper_server -> %d alive=%d", rc, alive); log_add(b);
                if (!alive) { ms_finish_fail("上传服务未起来（wallpaper_server 启动失败）"); break; }
            }
            pthread_mutex_lock(&g_lock); g_ap_on = 1; g_wifi_ok = 0; pthread_mutex_unlock(&g_lock);
            log_add("mode switch: AP up, V3s-AP, phone should auto-open the upload page");
            ms_finish_ok();
            break;
        default:
            ms_step = 0;
            break;
        }
        break;

    case MS_CLIENT_START: {
        /* v2.0.4: wpa_supplicant sets managed mode itself on start
         * (Grok reference) -- step 1 only verifies it did. If it did
         * not, ONE corrective round (kill wpa, down, `iw set type
         * managed`, up, wpa again) runs before giving up to the
         * reload fallback. The quiet window is lifted in step 0:
         * MS_CLIENT_WAIT polls via wifi_probe, which returns "not
         * connected" while quiet is set -- the soft switch is done,
         * probing must resume now. (ms_soft_fail re-opens quiet if
         * the corrective round fails and the reload fallback runs.) */
        switch (ms_step) {
        case 0: {
            char ssid[64] = "";
            if (!ms_saved_ssid_fn(ssid, sizeof(ssid))) {
                ms_finish_fail("没有已保存的 WiFi");
                break;
            }
            snprintf(ms_ssid, sizeof(ms_ssid), "%s", ssid);
            pthread_mutex_lock(&g_lock); snprintf(g_wifi_ssid, sizeof(g_wifi_ssid), "%s", ssid); pthread_mutex_unlock(&g_lock);
            g_wifi_quiet = 0;
            log_add("wifi: quiet window closed (soft switch done, probing resumes)");
            ms_shell_fn("mkdir -p /var/run/wpa_supplicant");
            ms_shell_fn("wpa_supplicant -B -i wlan0 -c " CONF_PATH);
            ms_step = 1;
            ms_set_step("正在切换回 WiFi：正在连接 %s…", ssid);
            break;
        }
        case 1:
            if (ms_shell_fn("iw dev wlan0 info 2>/dev/null | grep -q \"type managed\"") != 0) {
                log_add("mode: wpa_supplicant up but type is not managed, trying iw set type managed ...");
                ms_step = 2;
                break;
            }
            log_add("mode: type now managed");
            ms_enter_client_wait();
            break;
        case 2:
            ms_shell_fn("killall wpa_supplicant 2>/dev/null; rm -f /var/run/wpa_supplicant/wlan0; sleep 1");
            ms_shell_fn("ip link set wlan0 down 2>/dev/null; iw dev wlan0 set type managed 2>/dev/null; ip link set wlan0 up; sleep 1");
            ms_shell_fn("wpa_supplicant -B -i wlan0 -c " CONF_PATH);
            ms_step = 3;
            break;
        case 3:
            if (ms_shell_fn("iw dev wlan0 info 2>/dev/null | grep -q \"type managed\"") != 0) {
                ms_soft_fail("wpa_supplicant 未能置成 managed 模式");
                break;
            }
            log_add("mode: type now managed (after iw set type managed)");
            ms_enter_client_wait();
            break;
        default:
            ms_step = 0;
            break;
        }
        break;
    }

    case MS_CLIENT_WAIT: {
        /* Same poll discipline as v1.9.3 wait_wifi_connected: udhcpc
         * only AFTER COMPLETED (earlier it exits before association
         * finishes and no DHCP client is left), max 2 tries. */
        char state[64] = "", ssid[64] = "";
        int has_ip = 0;
        int completed = ms_probe_fn(state, sizeof(state), ssid, sizeof(ssid), &has_ip);
        if (completed && !strcmp(ssid, ms_ssid)) {
            if (has_ip) {
                ensure_dns();
                pthread_mutex_lock(&g_lock); g_wifi_ok = 1; pthread_mutex_unlock(&g_lock);
                char okb[128]; snprintf(okb, sizeof(okb), "已连接 %s", ms_ssid);
                set_status(okb);
                log_add("mode switch: client reconnected");
                ms_finish_ok();
                break;
            }
            if (ms_dhcp_tries < 2) {
                ms_dhcp_tries++;
                log_add("mode switch: COMPLETED but no IP, udhcpc again ...");
                ms_shell_fn("udhcpc -i wlan0 -n -q -t 3");
                ensure_dns();
            }
        }
        if (ms_now_fn() > ms_conn_deadline_ms) {
            char reason[160];
            snprintf(reason, sizeof(reason), "连接 %s 超时", ms_ssid);
            ms_finish_fail(reason);
        }
        /* else: still inside 20s, next tick polls again */
        break;
    }

    default:
        ms_state = MS_IDLE;
        break;
    }
}
