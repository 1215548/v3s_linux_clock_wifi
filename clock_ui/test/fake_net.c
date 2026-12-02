/* fake_net.c -- LD_PRELOAD harness for host-testing dhcp_server WITHOUT
 * real network I/O (this sandbox blocks UDP sendto with EPERM).
 *
 * What it does:
 *   - Loads a queue of synthetic inbound DHCP packets from $FAKE_PKTS
 *     (sequence of [uint32 LE length][bytes]) at startup.
 *   - Intercepts select(): while the queue is non-empty, reports the
 *     server socket readable at once; otherwise calls the real select.
 *   - Intercepts recvfrom(): pops the next queued packet.
 *   - Intercepts sendto(): NEVER calls the real sendto; logs the
 *     destination (IP:port), length, DHCP message type (option 53),
 *     yiaddr and flags to $FAKE_LOG, and returns len (pretend success).
 *   - Intercepts ioctl(): for SIOCSARP logs the arpreq (IP, MAC, flags,
 *     dev); returns 0, or -1 with EINVAL when $FAKE_IOCTL_FAIL=1 (to
 *     exercise the `arp -s` fallback). Other ioctls go to the real one.
 *   - Intercepts system(): logs the command to $FAKE_LOG, returns 0.
 *
 * The server binary under test is the REAL one (host build of
 * dhcp_server.c); the shim only fakes the network syscalls around it.
 * Build: gcc -O2 -shared -fPIC -o fake_net.so fake_net.c -ldl
 * Run:   FAKE_PKTS=/tmp/fake_pkts.bin FAKE_LOG=/tmp/fake_net.log \
 *        LD_PRELOAD=./fake_net.so /tmp/dhcp_server_host -i lo --port 1067 ...
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <errno.h>
#include <dlfcn.h>
#include <unistd.h>
#include <fcntl.h>
#include <arpa/inet.h>
#include <net/if_arp.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <sys/ioctl.h>
#include <sys/types.h>

#define MAX_PKTS 16
#define MAX_PKT 2048

static uint8_t pkts[MAX_PKTS][MAX_PKT];
static uint32_t pkt_len[MAX_PKTS];
static int n_pkts = 0, next_pkt = 0;

static void shim_log(const char *fmt, ...)
{
    const char *path = getenv("FAKE_LOG");
    if (!path) path = "/tmp/fake_net.log";
    FILE *f = fopen(path, "a");
    if (!f) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc('\n', f);
    fclose(f);
}

static void load_queue(void)
{
    const char *path = getenv("FAKE_PKTS");
    if (!path) path = "/tmp/fake_pkts.bin";
    FILE *f = fopen(path, "rb");
    if (!f) return;
    while (n_pkts < MAX_PKTS) {
        uint32_t len = 0;
        if (fread(&len, 4, 1, f) != 1) break;
        if (len == 0 || len > MAX_PKT) break;
        if (fread(pkts[n_pkts], 1, len, f) != len) break;
        pkt_len[n_pkts] = len;
        n_pkts++;
    }
    fclose(f);
}

__attribute__((constructor)) static void fake_net_init(void)
{
    load_queue();
    shim_log("SHIM up: %d queued packet(s)", n_pkts);
}

/* ---- select: fake readability while packets are queued ---- */
typedef int (*select_fn)(int, fd_set *, fd_set *, fd_set *, struct timeval *);
int select(int nfds, fd_set *r, fd_set *w, fd_set *e, struct timeval *tv)
{
    static select_fn real_select = NULL;
    if (!real_select) real_select = (select_fn)dlsym(RTLD_NEXT, "select");
    if (next_pkt < n_pkts && r) {
        FD_ZERO(r);
        FD_SET(nfds - 1, r);   /* server calls select(sock+1, ...) */
        return 1;
    }
    return real_select(nfds, r, w, e, tv);
}

/* ---- recvfrom: pop the next queued packet ---- */
typedef ssize_t (*recvfrom_fn)(int, void *, size_t, int, struct sockaddr *, socklen_t *);
ssize_t recvfrom(int fd, void *buf, size_t n, int flags,
                 struct sockaddr *addr, socklen_t *addrlen)
{
    static recvfrom_fn real_recvfrom = NULL;
    if (!real_recvfrom) real_recvfrom = (recvfrom_fn)dlsym(RTLD_NEXT, "recvfrom");
    if (next_pkt < n_pkts) {
        uint32_t len = pkt_len[next_pkt];
        if (len > n) len = (uint32_t)n;
        memcpy(buf, pkts[next_pkt], len);
        /* the server ignores the sender address; give it a dummy one */
        if (addr && addrlen && *addrlen >= sizeof(struct sockaddr_in)) {
            struct sockaddr_in *sin = (struct sockaddr_in *)addr;
            memset(sin, 0, sizeof *sin);
            sin->sin_family = AF_INET;
            sin->sin_addr.s_addr = htonl(0x7f000001);
            sin->sin_port = htons(68);
            *addrlen = sizeof *sin;
        }
        shim_log("RECVFROM pkt %d len=%u (synthetic)", next_pkt + 1, len);
        next_pkt++;
        return (ssize_t)len;
    }
    return real_recvfrom(fd, buf, n, flags, addr, addrlen);
}

/* ---- sendto: log the destination, never send ---- */
typedef ssize_t (*sendto_fn)(int, const void *, size_t, int, const struct sockaddr *, socklen_t);
ssize_t sendto(int fd, const void *buf, size_t n, int flags,
               const struct sockaddr *addr, socklen_t addrlen)
{
    (void)fd; (void)flags; (void)addrlen;
    const uint8_t *p = (const uint8_t *)buf;
    char dst[64] = "?";
    if (addr && addr->sa_family == AF_INET) {
        const struct sockaddr_in *sin = (const struct sockaddr_in *)addr;
        snprintf(dst, sizeof dst, "%s:%d", inet_ntoa(sin->sin_addr), ntohs(sin->sin_port));
    }
    /* DHCP header: op(1) htype hlen hops xid(4) secs flags(2) ciaddr yiaddr siaddr ... */
    uint32_t yiaddr = 0;
    uint16_t dflags = 0;
    int msgtype = -1;
    if (n >= 240) {
        yiaddr = *(const uint32_t *)(p + 16);
        dflags = ntohs(*(const uint16_t *)(p + 10));
        /* options start at 240; find option 53 */
        const uint8_t *o = p + 240;
        const uint8_t *end = p + n;
        while (o + 2 <= end && *o != 255) {
            if (*o == 0) { o++; continue; }
            if (o + 2 + o[1] > end) break;
            if (*o == 53 && o[1] >= 1) { msgtype = o[2]; break; }
            o += 2 + o[1];
        }
    }
    char yip[16] = "";
    struct in_addr ya;
    ya.s_addr = yiaddr;
    snprintf(yip, sizeof yip, "%s", inet_ntoa(ya));
    shim_log("SENDTO dst=%s len=%zu dhcp_type=%d yiaddr=%s flags=0x%04x",
             dst, n, msgtype, yip, dflags);
    return (ssize_t)n;   /* pretend success */
}

/* ---- ioctl: log SIOCSARP, optionally fail it ---- */
int ioctl(int fd, unsigned long request, ...)
{
    static int (*real_ioctl)(int, unsigned long, void *) = NULL;
    if (!real_ioctl) real_ioctl = (int (*)(int, unsigned long, void *))dlsym(RTLD_NEXT, "ioctl");
    va_list ap;
    va_start(ap, request);
    void *arg = va_arg(ap, void *);
    va_end(ap);
    if (request == SIOCSARP) {
        const struct arpreq *ar = (const struct arpreq *)arg;
        const struct sockaddr_in *sin = (const struct sockaddr_in *)&ar->arp_pa;
        char ipb[16];
        snprintf(ipb, sizeof ipb, "%s", inet_ntoa(sin->sin_addr));
        const uint8_t *m = (const uint8_t *)ar->arp_ha.sa_data;
        shim_log("SIOCSARP ip=%s mac=%02x:%02x:%02x:%02x:%02x:%02x flags=0x%x dev=%s",
                 ipb, m[0], m[1], m[2], m[3], m[4], m[5],
                 ar->arp_flags, ar->arp_dev);
        if (getenv("FAKE_IOCTL_FAIL")) {
            errno = EINVAL;
            return -1;
        }
        return 0;
    }
    return real_ioctl(fd, request, arg);
}

/* ---- system: log the command, do not run it ---- */
int system(const char *cmd)
{
    shim_log("SYSTEM %s", cmd ? cmd : "(null)");
    return 0;
}
