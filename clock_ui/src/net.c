/* net.c -- moved verbatim from main_clock.c (v1.1); no behaviour change. */
#include "net.h"


int dns_resolve(const char *host, struct in_addr *out)
{
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return -1;
    struct timeval tv = {3, 0}; setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    uint8_t q[256]; memset(q, 0, sizeof(q));
    q[0] = 0x12; q[1] = 0x34; q[2] = 0x01; q[3] = 0x00; q[4] = 0x00; q[5] = 0x01;
    int n = 12;
    const char *p = host;
    while (*p) {
        const char *dot = strchr(p, '.');
        int len = dot ? (int)(dot - p) : (int)strlen(p);
        if (len <= 0 || len > 63 || n + len + 1 >= (int)sizeof(q)) { close(fd); return -1; }
        q[n++] = (uint8_t)len; memcpy(q + n, p, len); n += len;
        p = dot ? dot + 1 : p + len;
    }
    q[n++] = 0; q[n++] = 0; q[n++] = 1; q[n++] = 0; q[n++] = 1;  /* QTYPE=A QCLASS=IN */
    struct sockaddr_in dns = {.sin_family = AF_INET, .sin_port = htons(53)};
    dns.sin_addr.s_addr = inet_addr("114.114.114.114");
    if (sendto(fd, q, n, 0, (struct sockaddr *)&dns, sizeof(dns)) < 0) { close(fd); return -1; }
    uint8_t r[512];
    ssize_t rn = recv(fd, r, sizeof(r), 0);
    close(fd);
    if (rn < 12 || r[0] != 0x12 || r[1] != 0x34 || (r[3] & 0x0f) != 0) return -1;
    int ancount = (r[6] << 8) | r[7];
    int off = 12;
    /* 跳过 question */
    while (off < rn && r[off]) off += r[off] + 1;
    off += 5; /* 结束 0 + QTYPE(2) + QCLASS(2) */
    for (int i = 0; i < ancount && off + 10 <= rn; i++) {
        if ((r[off] & 0xc0) == 0xc0) off += 2; else { while (off < rn && r[off]) off += r[off] + 1; off++; }
        int type = (r[off] << 8) | r[off+1]; int rdlen = (r[off+8] << 8) | r[off+9];
        off += 10;
        if (type == 1 && rdlen == 4 && off + 4 <= rn) { memcpy(out, r + off, 4); return 0; }
        off += rdlen;
    }
    return -1;
}
int sntp_once(const char *host, time_t *out_t)
{
    struct in_addr ip;
    if (dns_resolve(host, &ip) != 0) return -1;
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return -1;
    struct timeval tv = {3, 0}; setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    uint8_t pkt[48]; memset(pkt, 0, sizeof(pkt));
    pkt[0] = 0x1b;   /* LI=0 VN=3 Mode=3 client */
    struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts);
    uint32_t sec = (uint32_t)ts.tv_sec + 2208988800U;
    pkt[40] = (sec >> 24) & 0xff; pkt[41] = (sec >> 16) & 0xff; pkt[42] = (sec >> 8) & 0xff; pkt[43] = sec & 0xff;
    struct sockaddr_in srv = {.sin_family = AF_INET, .sin_port = htons(123), .sin_addr = ip};
    if (sendto(fd, pkt, sizeof(pkt), 0, (struct sockaddr *)&srv, sizeof(srv)) < 0) { close(fd); return -1; }
    uint8_t rep[48];
    if (recv(fd, rep, sizeof(rep), 0) < 48) { close(fd); return -1; }
    close(fd);
    uint32_t tx = ((uint32_t)rep[40] << 24) | ((uint32_t)rep[41] << 16) | ((uint32_t)rep[42] << 8) | rep[43];
    if (tx < 2208988800U) return -1;
    *out_t = (time_t)(tx - 2208988800U);
    return 0;
}
/* v2.5: at most one NTP attempt runs at a time. g_ntp_running is the
 * guard (1 while ntp_thread runs); g_ntp_settled latches 1 the moment
 * the LATEST attempt FINISHES (ok or fail) -- a fresh attempt resets
 * it to 0 first, so a waiter never mistakes a stale settle for the
 * new attempt's. Every exit path of ntp_thread sets settled + clears
 * running, so a failed attempt can never leave the warm-up thread
 * (or a later caller) waiting forever; if pthread_create itself
 * fails, the caller sets settled immediately for the same reason.
 * This thread is NOT a run_thread() worker: it must not set
 * g_worker_busy (an NTP sync in flight must not make the warm-up
 * thread skip its downloads as "worker busy"). */
void *ntp_thread(void *arg)
{
    (void)arg;
    time_t t;
    const char *hosts[] = {"ntp.aliyun.com", "pool.ntp.org", "cn.pool.ntp.org", NULL};
    for (int i = 0; hosts[i]; i++) {
        char buf[160];
        snprintf(buf, sizeof(buf), "ntp: trying %s", hosts[i]);
        pthread_mutex_lock(&g_lock); snprintf(g_ntp_status, sizeof(g_ntp_status), "正在同步 %s ...", hosts[i]); pthread_mutex_unlock(&g_lock);
        log_add(buf);
        if (sntp_once(hosts[i], &t) == 0) {
            struct timeval tv = {.tv_sec = t, .tv_usec = 0};
            if (settimeofday(&tv, NULL) == 0) {
                pthread_mutex_lock(&g_lock); snprintf(g_ntp_status, sizeof(g_ntp_status), "NTP 同步成功（%s）", hosts[i]); pthread_mutex_unlock(&g_lock);
                log_add("ntp: sync ok");
                goto done;
            }
            pthread_mutex_lock(&g_lock); snprintf(g_ntp_status, sizeof(g_ntp_status), "NTP 收到时间但设置失败（需 root）"); pthread_mutex_unlock(&g_lock);
            log_add("ntp: settimeofday failed");
            goto done;
        }
        log_add("ntp: timeout/fail");
    }
    pthread_mutex_lock(&g_lock); snprintf(g_ntp_status, sizeof(g_ntp_status), "NTP 同步失败：三个服务器都无响应"); pthread_mutex_unlock(&g_lock);
done:
    pthread_mutex_lock(&g_lock);
    g_ntp_settled = 1;
    g_ntp_running = 0;
    pthread_mutex_unlock(&g_lock);
    return NULL;
}

int ntp_try_once_async(void)
{
    pthread_mutex_lock(&g_lock);
    if (g_ntp_running) { pthread_mutex_unlock(&g_lock); return 0; }
    g_ntp_running = 1;
    g_ntp_settled = 0;   /* a fresh attempt is in flight; the old settle is stale */
    pthread_mutex_unlock(&g_lock);
    pthread_t th;
    if (pthread_create(&th, NULL, ntp_thread, NULL) != 0) {
        pthread_mutex_lock(&g_lock);
        g_ntp_running = 0;
        g_ntp_settled = 1;   /* no thread will ever settle it -- do not leave waiters hanging */
        pthread_mutex_unlock(&g_lock);
        log_add("ntp: pthread_create failed");
        return 0;
    }
    pthread_detach(th);
    return 1;
}

/* v2.15: tiny config file for the NTP auto-sync interval. Mirrors
 * wallpaper.c wp_config_load/save (same file shape, same rules):
 * one line "interval_min=N"; missing file keeps the default (30);
 * only 0/15/30/60/120 are accepted, any other number falls back to
 * 30; unrelated lines are ignored. */
static int ntp_interval_valid(int m)
{
    return m == 0 || m == 15 || m == 30 || m == 60 || m == 120;
}

void ntp_config_load(void)
{
    FILE *f = fopen(NTP_CONF, "r");
    if (!f) return;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "interval_min=", 13) == 0) {
            int m = atoi(line + 13);
            g_ntp_auto_min = ntp_interval_valid(m) ? m : 30;
        }
    }
    fclose(f);
}

void ntp_config_save(void)
{
    FILE *f = fopen(NTP_CONF, "w");
    if (!f) return;
    fprintf(f, "interval_min=%d\n", g_ntp_auto_min);
    fclose(f);
}
