/* Host test for v2.0.3 dhcp_lease_watch_tick (mode_sm.c) -- the DHCP
 * verification must check for a COMPLETED LEASE, not just a listening
 * socket. Board 2026-12-01 01:00: the server IS alive and OFFERed
 * 192.168.10.20 to the phone (42:21:f5:45:0e:d6), but the phone stayed
 * on 169.254.x -- the handshake never completed (OFFER out, no ACK).
 * The watch tails the dhcp_server log file (/tmp/dhcp.log, v2 server
 * mirrors its handshake lines there) and:
 *   1. logs "mode: dhcp lease ACKed for <mac> -> <ip>" on an ACK;
 *   2. logs "mode: dhcp OFFER sent but no ACK ..." if an OFFER goes
 *      unanswered for 30s (once per episode), and never tears the AP
 *      down (that is the caller's decision -- here: nothing fails);
 *   3. stays silent when the log file does not exist (old server).
 * The watch takes the time as a parameter, so the 30s timeout is
 * tested with fake times, not real waiting. The log path is a
 * parameter too (a temp file here).
 * Build: gcc -O1 -g -I. -Isrc test/test_dhcp_watch.c [all src .c except
 *        main.c] [all lvgl .c] lv_drivers/indev/evdev.c
 *        lv_font_gb2312_16.c lv_font_gb2312_28.c -lpthread -lm
 * Exit 0 = all checks pass. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "common.h"
#include "mode_sm.h"

static int failures = 0;
#define CHECK(cond, msg) do { \
    if (cond) printf("PASS: %s\n", msg); \
    else { printf("FAIL: %s\n", msg); failures++; } \
} while (0)

#define LOGPATH "/tmp/dhcp_watch_test.log"

static void append_line(const char *line)
{
    FILE *f = fopen(LOGPATH, "a");
    if (f) { fputs(line, f); fputc('\n', f); fclose(f); }
}

static void clear_log(void)
{
    pthread_mutex_lock(&g_lock);
    g_log[0] = 0;
    pthread_mutex_unlock(&g_lock);
}

static int log_has(const char *sub)
{
    pthread_mutex_lock(&g_lock);
    int r = strstr(g_log, sub) != NULL;
    pthread_mutex_unlock(&g_lock);
    return r;
}

int main(void)
{
    unlink(LOGPATH);
    dhcp_lease_watch_reset();
    clear_log();

    /* ---- 1. OFFER then ACK: the ACK is logged, no warning ---- */
    append_line("[08:40:52] OFFER 192.168.10.20 to 42:21:f5:45:0e:d6");
    dhcp_lease_watch_tick(0, LOGPATH);
    CHECK(!log_has("ACKed"), "watch/1: OFFER alone logs no ACK");
    append_line("[08:40:53] REQUEST from 42:21:f5:45:0e:d6 for 192.168.10.20");
    append_line("[08:40:53] ACK 192.168.10.20 to 42:21:f5:45:0e:d6 (request, lease 3600s)");
    dhcp_lease_watch_tick(1000, LOGPATH);
    CHECK(log_has("mode: dhcp lease ACKed for 42:21:f5:45:0e:d6 -> 192.168.10.20"),
          "watch/1: ACK logs the completed lease (mac -> ip)");
    CHECK(!log_has("no ACK"), "watch/1: no no-ACK warning after an ACK");
    dhcp_lease_watch_tick(40000, LOGPATH);
    CHECK(!log_has("no ACK"), "watch/1: still no warning 40s later (episode closed)");

    /* ---- 2. OFFER, no ACK: silent at 10s, warning at 31s ---- */
    dhcp_lease_watch_reset();
    clear_log();
    unlink(LOGPATH);
    append_line("[08:42:47] OFFER 192.168.10.20 to 42:21:f5:45:0e:d6");
    dhcp_lease_watch_tick(0, LOGPATH);
    dhcp_lease_watch_tick(10000, LOGPATH);
    CHECK(!log_has("no ACK"), "watch/2: no warning 10s after an OFFER");
    dhcp_lease_watch_tick(31000, LOGPATH);
    CHECK(log_has("mode: dhcp OFFER sent but no ACK - phone not completing handshake"),
          "watch/2: warning fires 31s after an unanswered OFFER");
    CHECK(log_has("AP stays up"), "watch/2: warning says the AP stays up (no teardown)");
    clear_log();
    dhcp_lease_watch_tick(60000, LOGPATH);
    CHECK(!log_has("no ACK"), "watch/2: warning fires once per episode, not every tick");

    /* ---- 3. repeat OFFERs (board: every ~2s) do not reset the 30s clock ---- */
    dhcp_lease_watch_reset();
    clear_log();
    unlink(LOGPATH);
    append_line("[08:42:47] OFFER 192.168.10.20 to 42:21:f5:45:0e:d6");
    dhcp_lease_watch_tick(0, LOGPATH);
    for (long t = 2000; t <= 30000; t += 2000) {
        char b[96];
        snprintf(b, sizeof(b), "[08:42:%02ld] OFFER 192.168.10.20 to 42:21:f5:45:0e:d6", 47 + t / 1000);
        append_line(b);
        dhcp_lease_watch_tick(t, LOGPATH);
    }
    CHECK(!log_has("no ACK"), "watch/3: repeat OFFERs keep the episode open, no warning yet at 30s");
    dhcp_lease_watch_tick(31000, LOGPATH);
    CHECK(log_has("no ACK"), "watch/3: warning fires 31s after the FIRST OFFER despite repeats");
    /* a late ACK still closes the episode and is logged */
    clear_log();
    append_line("[08:43:20] ACK 192.168.10.20 to 42:21:f5:45:0e:d6 (request, lease 3600s)");
    dhcp_lease_watch_tick(40000, LOGPATH);
    CHECK(log_has("mode: dhcp lease ACKed for 42:21:f5:45:0e:d6 -> 192.168.10.20"),
          "watch/3: late ACK is still logged and closes the episode");
    dhcp_lease_watch_tick(90000, LOGPATH);
    CHECK(!log_has("no ACK"), "watch/3: no warning after the late ACK");

    /* ---- 4. ACK for another phone does not close this phone's episode ---- */
    dhcp_lease_watch_reset();
    clear_log();
    unlink(LOGPATH);
    append_line("[08:44:00] OFFER 192.168.10.20 to 42:21:f5:45:0e:d6");
    dhcp_lease_watch_tick(0, LOGPATH);
    append_line("[08:44:05] ACK 192.168.10.21 to aa:bb:cc:dd:ee:ff (request, lease 3600s)");
    dhcp_lease_watch_tick(5000, LOGPATH);
    CHECK(log_has("mode: dhcp lease ACKed for aa:bb:cc:dd:ee:ff -> 192.168.10.21"),
          "watch/4: the other phone's ACK is logged too");
    dhcp_lease_watch_tick(31000, LOGPATH);
    CHECK(log_has("no ACK"), "watch/4: the first phone's episode still warns at 31s");

    /* ---- 5. missing log file: silent, no crash ---- */
    dhcp_lease_watch_reset();
    clear_log();
    unlink(LOGPATH);
    dhcp_lease_watch_tick(0, LOGPATH);
    dhcp_lease_watch_tick(100000, LOGPATH);
    pthread_mutex_lock(&g_lock);
    int empty = g_log[0] == 0;
    pthread_mutex_unlock(&g_lock);
    CHECK(empty, "watch/5: missing log file logs nothing (old server binary)");

    unlink(LOGPATH);
    printf(failures ? "DHCP_WATCH TEST: %d FAILURES\n" : "DHCP_WATCH TEST: all checks passed\n", failures);
    return failures ? 1 : 0;
}
