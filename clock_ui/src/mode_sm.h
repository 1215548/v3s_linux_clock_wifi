/* mode_sm.h -- v2.0.1: WiFi <-> AP mode switch as a MAIN-THREAD state machine.
 * Replaces ap_start_thread / ap_stop_thread (wallpaper.c, deleted in v2.0.1).
 * The old threads were long blocking system() chains holding the single
 * shared g_worker_busy flag with no timeout: while one ran, every button
 * on the wallpaper and network screens just showed "正忙，请稍等" and did
 * nothing, and if a thread wedged (or pthread_create failed, or the
 * status label was never refreshed after the thread ended) the whole UI
 * stayed stuck on "正忙，请稍等" forever. This machine does ONE short
 * step per 200ms ui_poll tick (same pattern as the v1.6 boot WiFi SM),
 * so the UI stays responsive, the status line shows the live state every
 * tick, and every exit path (success / failure / watchdog timeout) lands
 * in a defined state with g_worker_busy cleared.
 * v2.0.2: the v2.0.1 single 15s mechanical budget is gone -- each state
 * has its own deadline (STOP_OLD 8s, RESET 40s, AP_IP 5s, AP_HOSTAPD 8s,
 * AP_SERVICES 20s; client connect wait keeps its own 20s), because the
 * sleeps inside the earlier steps (~12s) ate the whole 15s budget and
 * the watchdog fired inside MS_AP_SERVICES before captive_portal /
 * wallpaper_server ever ran (board 2026-11-30 23:09). The verdict now
 * names the state it died in. MS_AP_SERVICES is split into logged
 * sub-steps with alive checks; captive_portal is optional.
 * v2.0.3: RESET is 40s (was 25s) because the rmmod now runs in the
 * background with an 8s+retry deadline per module (r8723bs 8s,
 * cfg80211 5s, one retry each); STOP_OLD verifies the old processes
 * are really dead before rmmod (killall + pidof, with a -9 retry);
 * the DHCP step verifies the server is LISTENING on UDP 67, not just
 * alive (pidof alone let a deaf server pass -- board 2026-12-01
 * 00:27, phone got APIPA 169.254.x).
 * v2.0.4: the main switch path does NOT reload the driver any more
 * (board 2026-12-01 01:57: AP->station / scan / restart-module all
 * hit the rmmod 8s unload timeout, rmmod stuck in rtw_ndev_uninit).
 * New state MS_SOFT (10s) between STOP_OLD and the mode daemons:
 * down + flush + up, driver stays loaded; hostapd / wpa_supplicant
 * set the interface mode themselves on start and the type is
 * verified with `iw dev wlan0 info` (log "mode: type now <managed/
 * AP>"); `iw set type` runs only as ONE corrective round when the
 * verify fails. The v2.0.3 reload (RESET 40s) is only the fallback
 * when the soft switch fails at any step, once per switch. Budgets
 * now: STOP_OLD 8s, SOFT 10s, RESET 40s, AP_IP 5s, AP_HOSTAPD 15s,
 * AP_SERVICES 20s, CLIENT_START 15s, CLIENT_WAIT 20s. The quiet
 * window opens at switch start (probe-pause while the interface
 * flaps) and lifts when the client wait starts probing. */
#ifndef MODE_SM_H
#define MODE_SM_H
#include "common.h"

/* Start a switch. Returns 1 if the switch started, 0 if refused (a
 * switch is already running, another worker is busy, or the boot WiFi
 * state machine is still active -- the caller shows mode_sm_status()).
 * Runs on the UI thread only. */
int  mode_sm_start_ap(void);      /* WiFi client -> AP (网页上传热点) */
int  mode_sm_start_client(void);  /* AP -> WiFi client */
void mode_sm_tick(void);          /* one step; called from ui_poll_cb every tick */
int  mode_sm_active(void);        /* 1 = a switch is in progress */
int  mode_sm_is_ap(void);         /* 1 = steady AP (网页上传) mode */
/* v2.0.2: is a switch-failure message pending? Set by ms_finish_fail,
 * cleared by the next switch start or by mode_sm_clear_fail() (the
 * wallpaper screen's 退出上传 tap in client mode dismisses it). */
int  mode_sm_has_fail(void);
void mode_sm_clear_fail(void);

/* Current mode string for the status lines, e.g.
 *   "当前：WiFi客户端（已连接 iPhone 13）"
 *   "当前：网页上传热点（V3s-AP）"
 *   "正在切换到网页上传：重启驱动…"
 *   "正在切换回 WiFi：正在连接 iPhone 13…"
 *   "切换失败：连接 iPhone 13 超时（已停在 WiFi 客户端，未连接）"
 * Never a bare "正忙，请稍等". */
void mode_sm_status(char *buf, size_t n);

/* v2.13: STA-mode upload service -- start wallpaper_server (same command
 * the AP switch uses) if it is not already running. Returns 1 if the
 * server is running afterwards, 0 if the start failed. Called once on
 * the g_wifi_ok 0->1 transition in ui_poll; the AP flow is untouched
 * (entering AP still kills + restarts it, leaving AP still kills it). */
int mode_sm_ensure_wallpaper_server(void);

/* Test injection (host tests replace these; production never calls them). */
void mode_sm_set_shell(int (*fn)(const char *cmd));
void mode_sm_set_probe(int (*fn)(char *state, size_t nstate, char *ssid, size_t nssid, int *has_ip));
void mode_sm_set_filecheck(int (*fn)(const char *path));
void mode_sm_set_now(long (*fn)(void));
void mode_sm_set_saved_ssid(int (*fn)(char *out, size_t n));
void mode_sm_set_udp(int (*fn)(int port));   /* v2.0.3: UDP-67 listening check */
void mode_sm_set_udp_owner(int (*fn)(int port, char *comm, size_t comm_n));  /* v2.0.3: UDP-67 socket owner */

/* v2.0.3: DHCP lease watch (board 2026-12-01 01:00: the server IS alive
 * and OFFERed 192.168.10.20, but the phone stayed on 169.254.x -- the
 * handshake never completed, so "listening on UDP 67" is NOT proof the
 * phone got an address). Tails the dhcp_server log file (v2 server
 * mirrors its handshake lines to /tmp/dhcp.log) for OFFER/ACK lines:
 * logs "mode: dhcp lease ACKed for <mac> -> <ip>" on a completed lease,
 * and "mode: dhcp OFFER sent but no ACK ..." if an OFFER goes
 * unanswered for 30s. Called from ui_poll_cb while in AP mode; never
 * fails the switch and never tears the AP down -- the phone may retry
 * and succeed on a later DISCOVER. With the old dhcp_server binary
 * (no /tmp/dhcp.log) it silently does nothing. */
void dhcp_lease_watch_tick(long now_ms, const char *logpath);
void dhcp_lease_watch_reset(void);

#endif /* MODE_SM_H */
