/* wifi.h -- v1.6: boot-path WiFi is a main-thread state machine (see wifi.c).
 * NO wifi_boot_thread / start_wifi_boot any more: board evidence 2026-11-30
 * (dbg / wifitrace / wifiidle) -- even creating an idle pthread crashes
 * right after the boot->conn switch, before the thread prints its first
 * line. Static glibc + 8MB default thread-stack mmap on a 64MB board.
 * Other threads (scan / connect-new / restart / wallpaper / NTP button)
 * are left as-is for now -- they use the same pthread_create and may hit
 * the same crash later, but they are NOT in the boot path. */
#ifndef WIFI_H
#define WIFI_H
#include "common.h"
extern char g_new_ssid[64];
extern char g_new_pass[128];
int wifi_connect_saved_inner(void);
void wifi_shutdown(void);  /* v1.5: exit cleanup -- kill wpa_supplicant, wlan0 down */
void *scan_thread(void *arg);
void *connect_new_thread(void *arg);
void *restart_wifi_thread(void *arg);

/* v2.0.4: test injection for the soft reset (scan / restart paths).
 * Host tests replace the shell + file checks so the "no rmmod" claim
 * is provable without a board; production never calls these. */
void wifi_set_shell(int (*fn)(const char *cmd));
void wifi_set_filecheck(int (*fn)(const char *path));

/* v2.0.1: public probe wrapper for the mode-switch state machine
 * (wifi_probe itself is static). Returns 1 if wpa_state==COMPLETED. */
int wifi_probe_pub(char *state, size_t nstate, char *ssid, size_t nssid, int *has_ip);

/* v2.0.3: live "are we online" check (COMPLETED + IP), heals the cached
 * g_wifi_ok flag on success. The 随机壁纸 gate and the wp auto-update
 * trigger use this instead of the cached flag (see wifi.c). */
int wifi_live_connected(void);

/* v1.6 boot WiFi state machine -- main thread only, driven from ui_poll_cb.
 * wifi_sm_start() is called once when the boot bar hits 100% (WiFi/8723
 * is OFF until then: no insmod, no wpa_supplicant, no wlan0 at startup).
 * wifi_sm_tick() does ONE short step per 200ms poll tick. When it returns
 * and wifi_sm_active() is 0, the attempt is over.
 * v2.1: the "进入菜单" button is gone -- ui_poll_cb auto-jumps to
 * scr_time on DONE (immediately on success, 2s after a timeout). */
void wifi_sm_start(void);
void wifi_sm_tick(void);
int  wifi_sm_active(void);
/* v2.1: host-test hook ONLY (test_conn_jump.c) -- force DONE with the
 * given outcome. Production code never calls this. */
void wifi_sm_force_done(int ok);

#endif /* WIFI_H */
