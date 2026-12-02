/* Host test for v2.0.3 repaint storm -- measures, with the real LVGL 8.3
 * and the real screens, the flushed pixels per tick in each state.
 * v2.0.4: the failing-AP setup in test 3 now forces the soft switch
 * to fail first (fake_wlan0 = 0) so the fallback reload reaches the
 * insmod failure -- the soft path never insmods, so fail_insmod
 * alone no longer fails the switch (same verdict as before).
 * and the real app code, WHAT actually gets redrawn per 200ms poll tick,
 * on the real screens. Board report 2026-12-01 00:18 (v2.0.2):
 *   A. password-field cursor jumps while typing
 *   B. wallpaper left list looks force-refreshed all the time
 *   D. ring drag stutters / does not follow the finger; wp left list
 *      sometimes shows on the menu page
 *   C. (separate, stale g_wifi_ok gate -- see test_wifi_gate below)
 * The test counts flushed pixels per tick via a counting flush_cb, so a
 * "repaint storm" shows up as numbers, not opinions. It runs against the
 * CURRENT tree first (expect FAILs that prove the bug), then again after
 * the fix (expect PASS).
 *
 * Scenarios:
 *  1. one-shot repaint: set g_need_repaint once -> exactly ONE full
 *     (800x480) flush in 10s, zero in later ticks.
 *  2. menu idle 10s: no full flush, tiny total px.
 *  3. wp idle with a PENDING mode-switch failure (real failing AP switch
 *     via the fake board): per-tick flushed px -- the v2.0.2 code rewrites
 *     the 760px status label with lv_label_set_text() EVERY tick while
 *     has_fail is true (lv_label_set_text invalidates unconditionally),
 *     so every tick redraws the label area forever.
 *  4. wp idle clean (no failure): ~0 px/tick.
 *  5. net typing: focus the password field, type 8 chars, then 10s of
 *     ticks -- cursor must stay at 8, no full flushes.
 *  6. ring drag: per-STEP flushed px must stay card-sized -- v2.0.2
 *     flushed a whole screen per drag step (move_foreground ->
 *     lv_obj_invalidate(parent)), so the bound is per step (< one
 *     full screen) plus a total bound of 8 full screens for the
 *     whole 12-step drag + 250ms snap.
 *  7. ghost: after scr_wp -> scr_menu (incl. with the wp source dropdown
 *     left OPEN), every descendant of scr_wp must be invisible.
 * Build: gcc -O1 -g -I. -Isrc test/test_repaint.c [all src .c except
 *        main.c] [all lvgl .c] lv_drivers/indev/evdev.c
 *        lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm
 * Exit 0 = all checks pass. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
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

/* ---- counting flush: records flushed pixels ----
 * NOTE: LVGL flushes in strips (draw buf is 800x100), so a full-screen
 * redraw arrives as several flush calls, never one 800x480 area. A
 * "full redraw" is therefore detected per 200ms window: total flushed
 * pixels in the window >= 800*480. */
static long flush_px_total = 0, flush_calls = 0, flush_max_area = 0;
static int dbg_areas = 0, dbg_printed = 0;  /* set to dump each flushed rect */
static void counting_flush(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *color_p)
{
    (void)color_p;
    long w = (long)area->x2 - area->x1 + 1, h = (long)area->y2 - area->y1 + 1;
    long px = w * h;
    flush_px_total += px;
    flush_calls++;
    if (px > flush_max_area) flush_max_area = px;
    if (dbg_areas && dbg_printed < 60) {
        printf("  flush rect (%d,%d)-(%d,%d) %ld px\n", (int)area->x1, (int)area->y1, (int)area->x2, (int)area->y2, px);
        dbg_printed++;
    }
    lv_disp_flush_ready(drv);
}
static void flush_reset(void) { flush_px_total = 0; flush_calls = 0; flush_max_area = 0; }
#define FULL_PX (800L * 480L)

/* ---- fake pointer indev ---- */
static lv_point_t stage_pt = {0, 0};
static lv_indev_state_t stage_state = LV_INDEV_STATE_REL;
static void fake_read(lv_indev_drv_t *drv, lv_indev_data_t *data)
{
    (void)drv;
    data->point = stage_pt;
    data->state = stage_state;
}
static void pump_ms(int ms)
{
    for (int i = 0; i < ms / 5; i++) { lv_tick_inc(5); lv_timer_handler(); usleep(500); }
}
/* one 200ms ui_poll window; advances the fake mode_sm clock with it */
static long fake_now = 0;
static long window_px(void)
{
    flush_reset();
    pump_ms(200);
    fake_now += 200;
    return flush_px_total;
}
static void press(int x, int y) { stage_pt.x = x; stage_pt.y = y; stage_state = LV_INDEV_STATE_PR; pump_ms(200); }
static void move_to(int x, int y) { stage_pt.x = x; stage_pt.y = y; pump_ms(200); }
static void release(void) { stage_state = LV_INDEV_STATE_REL; pump_ms(200); }
static void tap(int x, int y) { press(x, y); release(); }

/* ---- fake board for mode_sm (copied from test_mode_sm.c) ---- */
static int fake_wlan0 = 1, fake_mod = 1, fake_ap = 0;
static const char *fake_wpa_state = "";
static int fake_has_ip = 0, probe_calls = 0, complete_after = -1;
static int fail_insmod = 0, no_saved_ssid = 0;
static int fake_proc_dhcp = 0, fake_proc_captive = 0, fake_proc_www = 0;
static int fake_captive_installed = 1, fake_fail_www = 0;
/* v2.0.3: same STOP_OLD / UDP-67 fake state as test_mode_sm.c (the
 * failing-AP setup must pass the STOP_OLD verify and reach the insmod
 * failure, not fail early on an unhandled pidof).
 * v2.0.4: the setup now forces the soft switch to fail first
 * (fake_wlan0 = 0) -- the soft path never insmods, so the insmod
 * failure is only reachable via the fallback reload. */
static int fake_proc_wpa = 0, fake_proc_hostapd = 0, fake_proc_udhcpc = 0, fake_proc_iw = 0;
static int fake_rmmod_running = 0, fake_udp67 = 0;
static int fake_udp(int port) { return (port == 67) ? fake_udp67 : 0; }
/* v2.0.3: UDP-67 owner (simplified: no stuck-holder modeling here --
 * the repaint test's switch fails at the insmod step, before DHCP). */
static int fake_dhcp_pid = 1234;
static int fake_udp67_owner = 0;
static char fake_udp67_comm[64] = "";
static int fake_udp_owner(int port, char *comm, size_t n)
{
    if (port != 67 || !fake_udp67) { if (comm && n) comm[0] = 0; return 0; }
    if (comm && n) snprintf(comm, n, "%s", fake_udp67_comm);
    return fake_udp67_owner;
}
static int fake_shell(const char *cmd)
{
    if (strstr(cmd, "killall")) {
        if (strstr(cmd, "wpa_supplicant")) fake_proc_wpa = 0;
        if (strstr(cmd, "hostapd")) fake_proc_hostapd = 0;
        if (strstr(cmd, "udhcpc")) fake_proc_udhcpc = 0;
        if (strstr(cmd, "dhcp_server")) {
            fake_proc_dhcp = 0;
            if (fake_udp67_owner == fake_dhcp_pid) { fake_udp67 = 0; fake_udp67_owner = 0; fake_udp67_comm[0] = 0; }
        }
        if (strstr(cmd, "wallpaper_server")) fake_proc_www = 0;
        if (strstr(cmd, "captive_portal")) fake_proc_captive = 0;
        if (strstr(cmd, "iw")) fake_proc_iw = 0;
        return 0;
    }
    if (strncmp(cmd, "kill ", 5) == 0) {
        int pid = 0;
        if (sscanf(cmd + 5, "%d", &pid) == 1) {
            if (pid == fake_udp67_owner) { fake_udp67 = 0; fake_udp67_owner = 0; fake_udp67_comm[0] = 0; }
            if (pid == fake_dhcp_pid) fake_proc_dhcp = 0;
        }
        return 0;
    }
    if (strstr(cmd, "type AP")) return fake_ap ? 0 : 1;
    /* pidof checks before the bare "udhcpc" handler: "pidof udhcpc"
     * contains "udhcpc" (see test_mode_sm.c). */
    if (strstr(cmd, "pidof dhcp_server")) return fake_proc_dhcp ? 0 : 1;
    if (strstr(cmd, "pidof captive_portal")) return fake_proc_captive ? 0 : 1;
    if (strstr(cmd, "pidof wallpaper_server")) return fake_proc_www ? 0 : 1;
    if (strstr(cmd, "pidof wpa_supplicant")) return fake_proc_wpa ? 0 : 1;
    if (strstr(cmd, "pidof hostapd")) return fake_proc_hostapd ? 0 : 1;
    if (strstr(cmd, "pidof udhcpc")) return fake_proc_udhcpc ? 0 : 1;
    if (strstr(cmd, "pidof iw")) return fake_proc_iw ? 0 : 1;
    if (strstr(cmd, "pidof rmmod")) return fake_rmmod_running ? 0 : 1;
    if (strstr(cmd, "hostapd -B")) { fake_ap = 1; fake_proc_hostapd = 1; return 0; }
    if (strstr(cmd, "wpa_supplicant -B")) { fake_wpa_state = "ASSOCIATING"; fake_has_ip = 0; probe_calls = 0; fake_proc_wpa = 1; return 0; }
    if (strstr(cmd, "udhcpc")) { if (!strcmp(fake_wpa_state, "COMPLETED")) fake_has_ip = 1; fake_proc_udhcpc = 1; return 0; }
    if (strstr(cmd, "insmod")) { if (!fail_insmod) { fake_wlan0 = 1; fake_mod = 1; } return 0; }
    if (strstr(cmd, "rmmod")) { fake_wlan0 = 0; fake_mod = 0; fake_ap = 0; fake_wpa_state = ""; fake_has_ip = 0; return 0; }
    if (strstr(cmd, "dhcp_server &")) {
        if (fake_udp67 && fake_udp67_owner != 0 && fake_udp67_owner != fake_dhcp_pid) {
            fake_proc_dhcp = 0;   /* port held by someone else: bind fails */
        } else {
            fake_proc_dhcp = 1; fake_udp67 = 1; fake_udp67_owner = fake_dhcp_pid;
            snprintf(fake_udp67_comm, sizeof(fake_udp67_comm), "%s", "dhcp_server");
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
    if (complete_after >= 0 && probe_calls >= complete_after) { fake_wpa_state = "COMPLETED"; fake_has_ip = 1; }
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

/* recursive visibility check: every descendant of par must be invisible */
static int g_ghost_found = 0;
static void check_invisible(lv_obj_t *par)
{
    for (uint32_t k = 0; k < lv_obj_get_child_cnt(par); k++) {
        lv_obj_t *c = lv_obj_get_child(par, k);
        if (lv_obj_is_visible(c)) {
            lv_area_t ar; lv_obj_get_coords(c, &ar);
            printf("  ghost: visible child of inactive screen at (%d,%d)-(%d,%d)\n",
                   (int)ar.x1, (int)ar.y1, (int)ar.x2, (int)ar.y2);
            g_ghost_found++;
        }
        check_invisible(c);
    }
}

int main(void)
{
    lv_init();
    static lv_disp_draw_buf_t draw_buf;
    lv_disp_draw_buf_init(&draw_buf, buf1, NULL, 800 * 100);
    static lv_disp_drv_t disp_drv;
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = 800; disp_drv.ver_res = 480;
    disp_drv.flush_cb = counting_flush; disp_drv.draw_buf = &draw_buf;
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

    build_boot(); build_conn(); build_time(); build_menu();
    build_net(); build_wp(); build_comms(); build_nes();
    build_dev(); build_clock();
    lv_timer_create(ui_poll_cb, 200, NULL);

    /* ---- 1. one-shot repaint ---- */
    lv_scr_load(scr_menu);
    pump_ms(1000);  /* settle */
    pthread_mutex_lock(&g_lock); g_need_repaint = 1; pthread_mutex_unlock(&g_lock);
    int full_windows = 0;
    long tail_px = 0;
    for (int i = 0; i < 10; i++) {
        long w = window_px();
        if (w >= FULL_PX) full_windows++;
        if (i > 0) tail_px += w;
        printf("  repaint window %d: px=%ld\n", i, w);
    }
    printf("  repaint: full windows=%d tail px (windows 1..9)=%ld\n", full_windows, tail_px);
    CHECK(full_windows == 1, "one-shot repaint: exactly ONE full-screen window in 10 ticks after one flag set");
    CHECK(tail_px == 0, "one-shot repaint: zero flushed pixels after the first tick");

    /* ---- 2. menu idle 10s ---- */
    lv_scr_load(scr_menu);
    pump_ms(1000);
    long idle_total = 0; int idle_full = 0; long idle_max = 0;
    for (int i = 0; i < 50; i++) { long w = window_px(); idle_total += w; if (w >= FULL_PX) idle_full++; if (w > idle_max) idle_max = w; }
    printf("  menu idle 10s: total px=%ld full windows=%d max window px=%ld\n", idle_total, idle_full, idle_max);
    CHECK(idle_full == 0, "menu idle 10s: zero full-screen windows");
    CHECK(idle_max < 20000, "menu idle 10s: no tick flushes more than a small area (<20000px)");

    /* ---- 3. wp idle with a PENDING failure ---- */
    lv_scr_load(scr_wp);
    pump_ms(1000);
    fail_insmod = 1; fake_wlan0 = 0; fake_mod = 1; fake_ap = 0; fake_now = 0;
    /* v2.0.4: fake_wlan0 = 0 (was 1) -- the soft path never insmods,
     * so fail_insmod alone no longer fails the switch. A missing
     * wlan0 forces the soft switch to fail first, and the fallback
     * reload then hits the insmod failure -- same verdict family
     * ("驱动加载失败，wlan0 未出现") as before. */
    fake_wpa_state = ""; fake_has_ip = 0; probe_calls = 0; complete_after = -1;
    no_saved_ssid = 0; fake_proc_dhcp = 0; fake_proc_captive = 0; fake_proc_www = 0;
    fake_proc_wpa = 0; fake_proc_hostapd = 0; fake_proc_udhcpc = 0; fake_proc_iw = 0;
    fake_rmmod_running = 0; fake_udp67 = 0;
    fake_udp67_owner = 0; fake_udp67_comm[0] = 0;
    fake_captive_installed = 1; fake_fail_www = 0;
    pthread_mutex_lock(&g_lock); g_ap_on = 0; g_wifi_ok = 0; g_worker_busy = 0; pthread_mutex_unlock(&g_lock);
    mode_sm_start_ap();
    int guard = 0;
    while (mode_sm_active() && guard < 300) { window_px(); guard++; }
    CHECK(!mode_sm_active(), "wp fail setup: failing AP switch reaches a verdict");
    CHECK(mode_sm_has_fail(), "wp fail setup: failure is pending (has_fail)");
    dbg_areas = 1; dbg_printed = 0;  /* dump first flushed rects of the failing windows */
    long fail_total = 0; int fail_nonzero = 0; long fail_max = 0; long fail_tail = 0; int fail_tail_nonzero = 0;
    for (int i = 0; i < 50; i++) { long w = window_px(); fail_total += w; if (w > 0) fail_nonzero++; if (w > fail_max) fail_max = w; if (i > 0) { fail_tail += w; if (w > 0) fail_tail_nonzero++; } }
    dbg_areas = 0;
    printf("  wp pending-fail idle 10s: total px=%ld nonzero windows=%d/50 max window px=%ld tail px=%ld\n",
           fail_total, fail_nonzero, fail_max, fail_tail);
    /* The FIRST window may flush once (the 4 buttons are re-enabled when
     * the switch ends + the failure text is written once -- both one-time
     * state changes, measured 148,896 px). The storm is defined by
     * REPEATED flushing: windows 1..49 must be exactly zero. */
    CHECK(fail_max < FULL_PX, "wp pending-fail idle: no single tick flushes a full screen");
    CHECK(fail_tail == 0 && fail_tail_nonzero == 0, "wp pending-fail idle: zero flushed pixels after the first settling tick (label rewritten only on change)");
    CHECK(fail_total < FULL_PX, "wp pending-fail idle: total stays below one full screen over 10s (v2.0.2 was 1,747,896 px)");

    /* ---- 4. wp idle clean ---- */
    mode_sm_clear_fail();
    pump_ms(1000);
    long clean_total = 0; int clean_nonzero = 0;
    for (int i = 0; i < 50; i++) { long w = window_px(); clean_total += w; if (w > 0) clean_nonzero++; }
    printf("  wp clean idle 10s: total px=%ld nonzero windows=%d/50\n", clean_total, clean_nonzero);
    CHECK(clean_nonzero == 0, "wp clean idle: zero redraws over 10s");

    /* ---- 5. net typing: cursor must not move while ticks run ---- */
    lv_scr_load(scr_net);
    pump_ms(1000);
    tap(260, 380);  /* tap the password field -> focus + keyboard opens */
    CHECK(!lv_obj_has_flag(g_pass_kb, LV_OBJ_FLAG_HIDDEN), "typing setup: keyboard opens on field tap");
    for (int i = 0; i < 8; i++) { lv_textarea_add_char(g_pass_ta, (uint32_t)('a' + i)); pump_ms(40); }
    CHECK(lv_textarea_get_cursor_pos(g_pass_ta) == 8, "typing setup: cursor at 8 after 8 chars");
    int cursor_moved = 0; long type_total = 0; int type_full = 0;
    for (int i = 0; i < 50; i++) {
        long w = window_px(); type_total += w; if (w >= FULL_PX) type_full++;
        if (lv_textarea_get_cursor_pos(g_pass_ta) != 8) cursor_moved++;
    }
    printf("  typing idle 10s: cursor moved in %d/50 windows, total px=%ld full windows=%d\n", cursor_moved, type_total, type_full);
    CHECK(cursor_moved == 0, "typing: cursor stays at 8 across 10s of poll ticks");
    CHECK(type_full == 0, "typing: zero full-screen flushes across 10s of ticks");

    /* ---- 6. ring drag: per-step flushes stay card-sized ----
     * v2.0.3 reframe: the v2.0.2 bug was one WHOLE-SCREEN flush per
     * drag step (lv_obj_move_foreground -> lv_obj_invalidate(parent)),
     * so the bound is per STEP, not on the drag total: no single
     * move_to step may flush a full screen, and the drag total must
     * stay below 8 full screens (12 steps + 250ms snap). */
    lv_scr_load(scr_menu);
    pump_ms(1000);
    flush_reset();
    dbg_areas = 1; dbg_printed = 0;  /* dump flushed rects during the drag */
    /* drag along the ring 270 -> 200 deg in 12 steps */
    press(400 + (int)(150 * cos(270 * 3.14159265 / 180.0)), 258 + (int)(150 * sin(270 * 3.14159265 / 180.0)));
    long max_step_px = 0;
    for (int s = 1; s <= 12; s++) {
        double a = (270.0 - 70.0 * s / 12) * 3.14159265 / 180.0;
        long before = flush_px_total;
        move_to(400 + (int)(150 * cos(a)), 258 + (int)(150 * sin(a)));
        long step_px = flush_px_total - before;
        if (step_px > max_step_px) max_step_px = step_px;
    }
    release();
    pump_ms(600);  /* let the 250ms snap finish */
    dbg_areas = 0;
    printf("  ring drag: total px=%ld calls=%ld max single flush=%ld max step px=%ld\n",
           flush_px_total, flush_calls, flush_max_area, max_step_px);
    CHECK(max_step_px < FULL_PX, "ring drag: no single drag step flushes a full screen");
    CHECK(flush_px_total < 8 * FULL_PX, "ring drag: total stays below 8 full screens (12 steps + snap)");
    CHECK(flush_max_area < 800L * 200L, "ring drag: no single flush covers most of the screen");

    /* ---- 7. ghost: wp descendants invisible on the menu page ---- */
    lv_scr_load(scr_wp);
    pump_ms(500);
    tap(210, 86);  /* open the source dropdown, leave it open */
    pump_ms(500);
    lv_scr_load(scr_menu);
    pump_ms(500);
    g_ghost_found = 0;
    check_invisible(scr_wp);
    CHECK(g_ghost_found == 0, "ghost: no scr_wp descendant visible while scr_menu is active (dropdown left open)");

    printf(failures ? "REPAINT TEST: %d FAILURES\n" : "REPAINT TEST: all checks passed\n", failures);
    return failures ? 1 : 0;
}
