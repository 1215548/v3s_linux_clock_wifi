/*
 * dhcp_server.c - tiny standalone DHCP server for the V3s board
 *
 * Replaces the missing BusyBox udhcpd on the V3s (Allwinner V3s,
 * RTL8723BS in AP mode via hostapd). libc only, no other deps.
 *
 * Pool (defaults, match the V3s AP):
 *   server 192.168.10.1, pool 192.168.10.20 - 192.168.10.100,
 *   lease 3600s, mask 255.255.255.0, router 192.168.10.1,
 *   DNS 114.114.114.114 + 8.8.8.8, broadcast 192.168.10.255.
 *
 * Handles DISCOVER/OFFER, REQUEST/ACK/NAK, RELEASE, DECLINE, INFORM.
 * Leases live in memory and are persisted to a small text file
 * (default /tmp/dhcp.leases) so a restart re-offers the same IP.
 *
 * Build (ARM, static):
 *   arm-linux-gnueabihf-gcc -O2 -static -o dhcp_server dhcp_server.c
 * Build (host, for testing):
 *   gcc -O2 -o dhcp_server dhcp_server.c
 *
 * Run on the board (after hostapd is up and wlan0 has 192.168.10.1):
 *   dhcp_server -i wlan0 &
 * Phone then gets an IP automatically, no static-IP setup needed.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <getopt.h>
#include <arpa/inet.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <sys/types.h>

#define DHCP_PORT_SERVER 67
#define DHCP_PORT_CLIENT 68
#define DHCP_MAGIC 0x63825363u

/* DHCP message types (option 53) */
#define DHCPDISCOVER 1
#define DHCPOFFER    2
#define DHCPREQUEST  3
#define DHCPDECLINE  4
#define DHCPACK      5
#define DHCPNAK      6
#define DHCPRELEASE  7
#define DHCPINFORM   8

#define OFFER_TIMEOUT 60          /* an unanswered offer is held 60s */
#define MAX_LEASES 256
#define MAX_CLIENT_ID 32

struct dhcp_msg {
    uint8_t  op, htype, hlen, hops;
    uint32_t xid;
    uint16_t secs, flags;
    uint32_t ciaddr, yiaddr, siaddr, giaddr;
    uint8_t  chaddr[16];
    uint8_t  sname[64];
    uint8_t  file[128];
    uint32_t cookie;
    uint8_t  options[312];
} __attribute__((packed));

struct lease {
    uint32_t ip;                  /* network byte order */
    uint8_t  mac[6];
    uint8_t  client_id[MAX_CLIENT_ID];
    uint8_t  client_id_len;
    int      state;               /* 0 free, 1 offered, 2 leased */
    time_t   expiry;
};

static struct lease leases[MAX_LEASES];
static int nleases = 0;

static char     ifname[IFNAMSIZ] = "wlan0";
static uint32_t server_ip;        /* network byte order */
static uint32_t pool_start, pool_end;
static uint32_t netmask, router_ip, bcast_ip;
static uint32_t dns1, dns2;
static int      lease_time = 3600;
static int      server_port = DHCP_PORT_SERVER;
static int      client_port = DHCP_PORT_CLIENT;
static char     leases_file[256] = "/tmp/dhcp.leases";
static int      persist = 1;
static int      verbose = 0;

static void logline(const char *fmt, ...);
#include <stdarg.h>
static void logline(const char *fmt, ...)
{
    char ts[32];
    time_t now = time(NULL);
    struct tm tm;
    va_list ap;
    localtime_r(&now, &tm);
    strftime(ts, sizeof ts, "%H:%M:%S", &tm);
    fprintf(stdout, "[%s] ", ts);
    va_start(ap, fmt);
    vfprintf(stdout, fmt, ap);
    va_end(ap);
    fputc('\n', stdout);
    fflush(stdout);
}

static char *mac_str(const uint8_t *m, char *out)
{
    sprintf(out, "%02x:%02x:%02x:%02x:%02x:%02x",
            m[0], m[1], m[2], m[3], m[4], m[5]);
    return out;
}

static const char *ip_str(uint32_t ip, char *buf)
{
    struct in_addr a;
    a.s_addr = ip;
    strcpy(buf, inet_ntoa(a));
    return buf;
}

/* ---------- leases file ---------- */
static void save_leases(void)
{
    char tmp[300], ipb[16], macb[18];
    FILE *f;
    int i;
    if (!persist) return;
    snprintf(tmp, sizeof tmp, "%s.tmp", leases_file);
    f = fopen(tmp, "w");
    if (!f) { logline("warn: cannot write %s: %s", tmp, strerror(errno)); return; }
    for (i = 0; i < nleases; i++) {
        if (leases[i].state == 0) continue;
        mac_str(leases[i].mac, macb);
        fprintf(f, "%s %s %ld %d\n", ip_str(leases[i].ip, ipb), macb,
                (long)leases[i].expiry, leases[i].state);
    }
    fclose(f);
    rename(tmp, leases_file);
}

static void load_leases(void)
{
    char line[128], ips[16], macs[18];
    long expiry;
    int state, i;
    unsigned int m[6];
    FILE *f = fopen(leases_file, "r");
    time_t now = time(NULL);
    if (!f) return;
    while (fgets(line, sizeof line, f)) {
        if (sscanf(line, "%15s %17s %ld %d", ips, macs, &expiry, &state) != 4)
            continue;
        if (expiry <= now) continue;              /* expired: forget it */
        if (sscanf(macs, "%02x:%02x:%02x:%02x:%02x:%02x",
                   &m[0], &m[1], &m[2], &m[3], &m[4], &m[5]) != 6)
            continue;
        for (i = 0; i < nleases; i++)
            if (leases[i].ip == inet_addr(ips)) break;
        if (i >= nleases) continue;
        leases[i].state = (state == 2) ? 2 : 1;
        leases[i].expiry = expiry;
        for (int j = 0; j < 6; j++) leases[i].mac[j] = (uint8_t)m[j];
        logline("restored lease %s -> %s (state %d)", ips, macs, state);
    }
    fclose(f);
}

static void init_pool(void)
{
    uint32_t s = ntohl(pool_start), e = ntohl(pool_end), ip;
    nleases = 0;
    for (ip = s; ip <= e && nleases < MAX_LEASES; ip++)
        leases[nleases++].ip = htonl(ip);
    /* state/mac are zeroed by the static initializer */
}

/* find a lease by MAC, or by client-id when the client sent one */
static struct lease *find_by_client(const uint8_t *mac,
                                    const uint8_t *cid, int cid_len)
{
    int i;
    for (i = 0; i < nleases; i++) {
        if (leases[i].state == 0) continue;
        if (cid_len > 0 && leases[i].client_id_len == cid_len &&
            memcmp(leases[i].client_id, cid, cid_len) == 0)
            return &leases[i];
        if (cid_len == 0 && memcmp(leases[i].mac, mac, 6) == 0)
            return &leases[i];
        if (cid_len > 0 && leases[i].client_id_len == 0 &&
            memcmp(leases[i].mac, mac, 6) == 0)
            return &leases[i];
    }
    return NULL;
}

static struct lease *find_by_ip(uint32_t ip)
{
    int i;
    for (i = 0; i < nleases; i++)
        if (leases[i].ip == ip) return &leases[i];
    return NULL;
}

static void sweep_expired(void)
{
    time_t now = time(NULL);
    int i;
    for (i = 0; i < nleases; i++) {
        if (leases[i].state != 0 && leases[i].expiry <= now) {
            char ipb[16], macb[18];
            logline("lease expired: %s was %s",
                    ip_str(leases[i].ip, ipb), mac_str(leases[i].mac, macb));
            memset(&leases[i].mac, 0, sizeof leases[i].mac);
            leases[i].client_id_len = 0;
            leases[i].state = 0;
        }
    }
}

/* ---------- DHCP options ---------- */
/* returns pointer to option data and sets *len, or NULL */
static const uint8_t *get_option(const struct dhcp_msg *m, int mlen,
                                 int code, int *len)
{
    const uint8_t *p = m->options;
    const uint8_t *end = ((const uint8_t *)m) + mlen;
    if (mlen < 240 || m->cookie != htonl(DHCP_MAGIC)) return NULL;
    while (p < end) {
        int c = *p++;
        if (c == 0) continue;                    /* pad */
        if (c == 255) break;                     /* end */
        if (p >= end) break;
        int l = *p++;
        if (p + l > end) break;
        if (c == code) { *len = l; return p; }
        p += l;
    }
    return NULL;
}

static uint8_t *put_opt(uint8_t *p, int code, const void *data, int len)
{
    *p++ = (uint8_t)code;
    *p++ = (uint8_t)len;
    memcpy(p, data, len);
    return p + len;
}

/* build a reply; returns total length */
static int build_reply(const struct dhcp_msg *req, int type,
                       uint32_t yiaddr, uint8_t *out)
{
    struct dhcp_msg *r = (struct dhcp_msg *)out;
    uint8_t *p;
    uint32_t v32;
    uint8_t msgtype = (uint8_t)type;
    memset(r, 0, sizeof *r);
    r->op = 2;                                   /* BOOTREPLY */
    r->htype = 1;
    r->hlen = 6;
    r->xid = req->xid;
    r->flags = req->flags;
    r->ciaddr = req->ciaddr;
    r->yiaddr = yiaddr;
    r->siaddr = server_ip;
    memcpy(r->chaddr, req->chaddr, 16);
    r->cookie = htonl(DHCP_MAGIC);
    p = r->options;
    p = put_opt(p, 53, &msgtype, 1);
    p = put_opt(p, 54, &server_ip, 4);
    if (type != DHCPNAK) {
        v32 = htonl(lease_time);
        p = put_opt(p, 51, &v32, 4);
        p = put_opt(p, 1, &netmask, 4);
        p = put_opt(p, 3, &router_ip, 4);
        {
            uint32_t dns[2] = { dns1, dns2 };
            p = put_opt(p, 6, dns, 8);
        }
        p = put_opt(p, 28, &bcast_ip, 4);
    } else {
        const char *msg = "requested address not available";
        p = put_opt(p, 56, msg, strlen(msg));
    }
    *p++ = 255;
    return (int)((uint8_t *)p - out);
}

static int send_reply(int sock, const struct dhcp_msg *req,
                      const uint8_t *pkt, int pktlen)
{
    struct sockaddr_in dst;
    memset(&dst, 0, sizeof dst);
    dst.sin_family = AF_INET;
    dst.sin_port = htons(client_port);
    if (ntohs(req->flags) & 0x8000) {
        /* client asked for broadcast */
        dst.sin_addr.s_addr = bcast_ip;
        if (verbose) logline("reply via broadcast %s", inet_ntoa(dst.sin_addr));
    } else if (req->ciaddr) {
        dst.sin_addr.s_addr = req->ciaddr;
    } else {
        struct dhcp_msg *r = (struct dhcp_msg *)pkt;
        dst.sin_addr.s_addr = r->yiaddr;
    }
    return sendto(sock, pkt, pktlen, 0,
                  (struct sockaddr *)&dst, sizeof dst);
}

/* ---------- message handling ---------- */
static void handle_discover(int sock, const struct dhcp_msg *m, int mlen)
{
    int cid_len = 0;
    const uint8_t *cid = get_option(m, mlen, 61, &cid_len);
    struct lease *l = find_by_client(m->chaddr, cid, cid_len);
    char macb[18], ipb[16];
    uint8_t out[576];
    int len;
    time_t now = time(NULL);

    mac_str(m->chaddr, macb);
    if (l && l->state == 2 && l->expiry > now) {
        /* client already has a live lease: offer the same IP */
    } else if (l && l->state == 1 && l->expiry > now) {
        /* unanswered offer still held: offer the same IP again */
    } else {
        int i;
        l = NULL;
        for (i = 0; i < nleases; i++)
            if (leases[i].state == 0) { l = &leases[i]; break; }
        if (!l) {
            logline("DISCOVER from %s: no free addresses", macb);
            return;
        }
        l->state = 1;
        memcpy(l->mac, m->chaddr, 6);
        if (cid_len > 0 && cid_len <= MAX_CLIENT_ID) {
            memcpy(l->client_id, cid, cid_len);
            l->client_id_len = cid_len;
        } else {
            l->client_id_len = 0;
        }
        l->expiry = now + OFFER_TIMEOUT;
    }
    len = build_reply(m, DHCPOFFER, l->ip, out);
    if (send_reply(sock, m, out, len) < 0)
        logline("send OFFER failed: %s", strerror(errno));
    else
        logline("OFFER %s to %s", ip_str(l->ip, ipb), macb);
    save_leases();
}

static void send_ack(int sock, const struct dhcp_msg *m,
                     struct lease *l, const char *why)
{
    uint8_t out[576];
    int len;
    char ipb[16], macb[18];
    time_t now = time(NULL);
    l->state = 2;
    l->expiry = now + lease_time;
    memcpy(l->mac, m->chaddr, 6);
    len = build_reply(m, DHCPACK, l->ip, out);
    if (send_reply(sock, m, out, len) < 0)
        logline("send ACK failed: %s", strerror(errno));
    else
        logline("ACK %s to %s (%s, lease %ds)",
                ip_str(l->ip, ipb), mac_str(m->chaddr, macb), why, lease_time);
    save_leases();
}

static void send_nak(int sock, const struct dhcp_msg *m, const char *why)
{
    uint8_t out[576];
    int len;
    char macb[18];
    len = build_reply(m, DHCPNAK, 0, out);
    if (send_reply(sock, m, out, len) < 0)
        logline("send NAK failed: %s", strerror(errno));
    else
        logline("NAK to %s (%s)", mac_str(m->chaddr, macb), why);
}

static void handle_request(int sock, const struct dhcp_msg *m, int mlen)
{
    int cid_len = 0, sid_len = 0, rip_len = 0;
    const uint8_t *cid = get_option(m, mlen, 61, &cid_len);
    const uint8_t *sid = get_option(m, mlen, 54, &sid_len);
    const uint8_t *rip = get_option(m, mlen, 50, &rip_len);
    struct lease *l;
    char macb[18];

    mac_str(m->chaddr, macb);
    /* a REQUEST naming another server is not ours */
    if (sid && sid_len == 4 && memcmp(sid, &server_ip, 4) != 0) {
        if (verbose) logline("REQUEST from %s for another server, ignored", macb);
        return;
    }
    if (rip && rip_len == 4) {
        /* SELECTING / INIT-REBOOT: client asks for a specific IP */
        uint32_t want;
        memcpy(&want, rip, 4);
        l = find_by_ip(want);
        if (!l) {
            send_nak(sock, m, "requested IP out of pool");
            return;
        }
        if (l->state == 0 || memcmp(l->mac, m->chaddr, 6) == 0 ||
            (cid_len > 0 && l->client_id_len == cid_len &&
             memcmp(l->client_id, cid, cid_len) == 0)) {
            if (cid_len > 0 && cid_len <= MAX_CLIENT_ID) {
                memcpy(l->client_id, cid, cid_len);
                l->client_id_len = cid_len;
            }
            send_ack(sock, m, l, "selecting");
        } else {
            send_nak(sock, m, "requested IP in use by another client");
        }
        return;
    }
    if (m->ciaddr) {
        /* RENEWING: client already has an IP and wants it extended */
        l = find_by_ip(m->ciaddr);
        if (l && l->state == 2 && memcmp(l->mac, m->chaddr, 6) == 0) {
            send_ack(sock, m, l, "renewing");
        } else {
            send_nak(sock, m, "renewal for unknown/free address");
        }
        return;
    }
    if (verbose) logline("REQUEST from %s with no requested IP, ignored", macb);
}

static void handle_release(const struct dhcp_msg *m, int mlen)
{
    struct lease *l;
    char ipb[16], macb[18];
    (void)mlen;
    if (!m->ciaddr) return;
    l = find_by_ip(m->ciaddr);
    if (l && l->state != 0 && memcmp(l->mac, m->chaddr, 6) == 0) {
        logline("RELEASE %s from %s",
                ip_str(l->ip, ipb), mac_str(m->chaddr, macb));
        memset(&l->mac, 0, sizeof l->mac);
        l->client_id_len = 0;
        l->state = 0;
        save_leases();
    }
}

static void handle_decline(const struct dhcp_msg *m, int mlen)
{
    int rip_len = 0;
    const uint8_t *rip = get_option(m, mlen, 50, &rip_len);
    struct lease *l;
    char ipb[16];
    if (!rip || rip_len != 4) return;
    uint32_t want;
    memcpy(&want, rip, 4);
    l = find_by_ip(want);
    if (l && l->state != 0) {
        logline("DECLINE %s (client reports conflict), freeing it",
                ip_str(l->ip, ipb));
        memset(&l->mac, 0, sizeof l->mac);
        l->client_id_len = 0;
        l->state = 0;
        save_leases();
    }
}

static void handle_inform(int sock, const struct dhcp_msg *m, int mlen)
{
    /* client already has an IP and just wants config: ACK it, no lease */
    uint8_t out[576];
    int len;
    char ipb[16];
    (void)mlen;
    if (!m->ciaddr) return;
    len = build_reply(m, DHCPACK, m->ciaddr, out);
    if (send_reply(sock, m, out, len) == 0)
        logline("INFORM ACK %s", ip_str(m->ciaddr, ipb));
}

static void handle_packet(int sock, const uint8_t *buf, int len)
{
    const struct dhcp_msg *m = (const struct dhcp_msg *)buf;
    int tlen = 0;
    const uint8_t *t;
    if (len < 240) return;
    if (m->op != 1) return;                       /* only BOOTREQUEST */
    if (m->htype != 1 || m->hlen != 6) return;    /* Ethernet only */
    if (m->cookie != htonl(DHCP_MAGIC)) return;
    t = get_option(m, len, 53, &tlen);
    if (!t || tlen < 1) return;
    switch (t[0]) {
    case DHCPDISCOVER: handle_discover(sock, m, len); break;
    case DHCPREQUEST:  handle_request(sock, m, len);  break;
    case DHCPRELEASE:  handle_release(m, len);        break;
    case DHCPDECLINE:  handle_decline(m, len);        break;
    case DHCPINFORM:   handle_inform(sock, m, len);   break;
    default:
        if (verbose) logline("unknown DHCP type %d, ignored", t[0]);
        break;
    }
}

static void usage(const char *prog)
{
    fprintf(stderr,
        "usage: %s [-i interface] [--ip a.b.c.d] [--pool-start a.b.c.d]\n"
        "           [--pool-end a.b.c.d] [--lease seconds] [--port N]\n"
        "           [--client-port N] [--leases-file path] [--no-persist] [-v]\n"
        "defaults: -i wlan0 --ip 192.168.10.1 --pool-start 192.168.10.20\n"
        "          --pool-end 192.168.10.100 --lease 3600 --port 67\n"
        "          --leases-file /tmp/dhcp.leases\n", prog);
}

int main(int argc, char **argv)
{
    static struct option long_opts[] = {
        { "interface",    required_argument, 0, 'i' },
        { "ip",           required_argument, 0, 1000 },
        { "pool-start",   required_argument, 0, 1001 },
        { "pool-end",     required_argument, 0, 1002 },
        { "lease",        required_argument, 0, 1003 },
        { "port",         required_argument, 0, 1004 },
        { "client-port",  required_argument, 0, 1007 },
        { "leases-file",  required_argument, 0, 1005 },
        { "no-persist",   no_argument,       0, 1006 },
        { "verbose",      no_argument,       0, 'v' },
        { "help",         no_argument,       0, 'h' },
        { 0, 0, 0, 0 }
    };
    int sock, opt, one = 1;
    struct sockaddr_in addr;
    char ipb[16], psb[16], peb[16];

    server_ip  = inet_addr("192.168.10.1");
    pool_start = inet_addr("192.168.10.20");
    pool_end   = inet_addr("192.168.10.100");
    netmask    = inet_addr("255.255.255.0");
    router_ip  = server_ip;
    bcast_ip   = inet_addr("192.168.10.255");
    dns1       = inet_addr("114.114.114.114");
    dns2       = inet_addr("8.8.8.8");

    while ((opt = getopt_long(argc, argv, "i:vh", long_opts, NULL)) != -1) {
        switch (opt) {
        case 'i':
            strncpy(ifname, optarg, sizeof ifname - 1);
            break;
        case 1000: server_ip  = inet_addr(optarg); break;
        case 1001: pool_start = inet_addr(optarg); break;
        case 1002: pool_end   = inet_addr(optarg); break;
        case 1003: lease_time = atoi(optarg); break;
        case 1004: server_port = atoi(optarg); break;
        case 1007: client_port = atoi(optarg); break;
        case 1005: strncpy(leases_file, optarg, sizeof leases_file - 1); break;
        case 1006: persist = 0; break;
        case 'v':  verbose = 1; break;
        case 'h':  usage(argv[0]); return 0;
        default:   usage(argv[0]); return 1;
        }
    }
    router_ip = server_ip;
    bcast_ip  = server_ip | ~netmask;
    if (ntohl(pool_start) > ntohl(pool_end) || lease_time <= 0) {
        fprintf(stderr, "bad pool or lease time\n");
        return 1;
    }

    sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0) { perror("socket"); return 1; }
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    setsockopt(sock, SOL_SOCKET, SO_BROADCAST, &one, sizeof one);
    if (setsockopt(sock, SOL_SOCKET, SO_BINDTODEVICE,
                   ifname, strlen(ifname)) < 0)
        fprintf(stderr, "warn: SO_BINDTODEVICE %s: %s (continuing)\n",
                ifname, strerror(errno));
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(server_port);
    if (bind(sock, (struct sockaddr *)&addr, sizeof addr) < 0) {
        perror("bind");
        return 1;
    }

    init_pool();
    load_leases();
    logline("dhcp_server up: interface %s, server %s, pool %s-%s, lease %ds",
            ifname, ip_str(server_ip, ipb),
            ip_str(pool_start, psb), ip_str(pool_end, peb), lease_time);
    logline("options: mask 255.255.255.0 router %s dns 114.114.114.114, 8.8.8.8",
            ip_str(router_ip, ipb));

    for (;;) {
        fd_set rfds;
        struct timeval tv = { 1, 0 };            /* 1s: sweep expired leases */
        uint8_t buf[576];
        int n;
        FD_ZERO(&rfds);
        FD_SET(sock, &rfds);
        n = select(sock + 1, &rfds, NULL, NULL, &tv);
        if (n < 0) {
            if (errno == EINTR) continue;
            perror("select");
            return 1;
        }
        sweep_expired();
        if (n == 0) continue;
        n = recvfrom(sock, buf, sizeof buf, 0, NULL, NULL);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN) continue;
            perror("recvfrom");
            continue;
        }
        handle_packet(sock, buf, n);
    }
    return 0;
}
