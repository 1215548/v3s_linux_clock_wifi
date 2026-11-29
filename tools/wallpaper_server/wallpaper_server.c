/* wallpaper_server.c - V3s wallpaper upload server, pure C, libc only.
 *
 * Replaces server/upload_server.py (board has no python3). Protocol is
 * byte-for-byte the same as the Python server, so www/index.html works
 * unchanged:
 *
 *   GET  /               -> www/index.html (upload page)
 *   GET  /index.html     -> same
 *   GET  /status         -> {"has_wallpaper":bool,"size":int,"mtime":int}
 *   GET  /wallpaper.png  -> current preview PNG (404 if none)
 *   GET  /preview        -> same as /wallpaper.png
 *   POST /upload         -> multipart/form-data:
 *        wallpaper = TRUE_COLOR 32bpp BGRA, 800*480*4 = 1536000 bytes
 *        preview   = PNG (optional, must start with PNG magic, < 5 MB)
 *        -> atomic write: <data>/wallpaper.truecolor.tmp then rename()
 *           (the LVGL board program polls mtime every 2 s and reloads)
 *        -> {"ok":true,"size":1536000}  or 400 {"ok":false,"err":"..."}
 *
 * Usage: wallpaper_server [--port 8080] [--root ./www] [--data /data]
 *        (also accepts a bare port number as the first argument)
 * Build: arm-linux-gnueabihf-gcc -O2 -static -o wallpaper_server wallpaper_server.c
 *        static on purpose: no runtime glibc / libnl dependency at all.
 * One connection at a time is fine: the phone uploads, then the page
 * polls /status - never two simultaneous clients in practice.
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#define RAW_SIZE 1536000          /* 800*480*4 TRUE_COLOR 32bpp BGRA */
#define MAX_BODY (8 * 1024 * 1024)/* raw 1.5 MB + PNG preview, headroom */
#define MAX_HDR  16384
#define PNG_MAX  (5 * 1024 * 1024)

static const char *g_root = "./www";
static const char *g_data = "/data";
static int g_port = 8080;

static void logline(const char *fmt, ...)
{
    char ts[16];
    time_t t = time(NULL);
    struct tm tmv;
    localtime_r(&t, &tmv);
    strftime(ts, sizeof ts, "%H:%M:%S", &tmv);
    fprintf(stderr, "[%s] ", ts);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    fflush(stderr);
}

/* ---- small helpers ------------------------------------------------- */

/* binary-safe substring search (glibc memmem) */
static const unsigned char *find_mem(const unsigned char *hay, size_t hlen,
                                     const unsigned char *needle, size_t nlen)
{
    if (nlen == 0 || hlen < nlen) return NULL;
    return memmem(hay, hlen, needle, nlen);
}

static bool read_exact(int fd, unsigned char *buf, size_t len)
{
    size_t got = 0;
    while (got < len) {
        ssize_t n = recv(fd, buf + got, len - got, 0);
        if (n < 0) { if (errno == EINTR) continue; return false; }
        if (n == 0) return false;
        got += (size_t)n;
    }
    return true;
}

static bool send_all(int fd, const void *buf, size_t len)
{
    const unsigned char *p = buf;
    while (len) {
        ssize_t n = send(fd, p, len, 0);
        if (n < 0) { if (errno == EINTR) continue; return false; }
        p += n; len -= (size_t)n;
    }
    return true;
}

static void send_resp(int fd, int code, const char *reason,
                      const char *ctype, const unsigned char *body, size_t len)
{
    char hdr[512];
    int hlen = snprintf(hdr, sizeof hdr,
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %zu\r\n"
        "Cache-Control: no-cache\r\n"
        "Connection: close\r\n"
        "\r\n", code, reason, ctype, len);
    send_all(fd, hdr, (size_t)hlen);
    if (len) send_all(fd, body, len);
}

static void send_json(int fd, int code, const char *reason, const char *json)
{
    send_resp(fd, code, reason, "application/json",
              (const unsigned char *)json, strlen(json));
}

static void send_text(int fd, int code, const char *reason, const char *text)
{
    send_resp(fd, code, reason, "text/plain",
              (const unsigned char *)text, strlen(text));
}

static void mkdir_p(const char *path)
{
    /* only one level is ever missing here (/data), but walk it anyway */
    char tmp[512];
    size_t n = strlen(path);
    if (n == 0 || n >= sizeof tmp) return;
    memcpy(tmp, path, n + 1);
    for (size_t i = 1; i <= n; i++) {
        if (tmp[i] == '/' || tmp[i] == '\0') {
            char save = tmp[i];
            tmp[i] = '\0';
            mkdir(tmp, 0755); /* EEXIST is fine */
            tmp[i] = save;
        }
    }
}

/* atomic write: tmp file + fsync + rename */
static bool write_atomic(const char *dir, const char *name,
                         const unsigned char *data, size_t len)
{
    char tmp[512], dst[512];
    snprintf(tmp, sizeof tmp, "%s/%s.tmp", dir, name);
    snprintf(dst, sizeof dst, "%s/%s", dir, name);
    int f = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (f < 0) return false;
    size_t off = 0;
    while (off < len) {
        ssize_t w = write(f, data + off, len - off);
        if (w < 0) { if (errno == EINTR) continue; close(f); return false; }
        off += (size_t)w;
    }
    fsync(f);
    if (close(f) < 0) return false;
    return rename(tmp, dst) == 0;
}

/* ---- static file serving ------------------------------------------- */

static void serve_file(int fd, const char *path, const char *ctype)
{
    FILE *f = fopen(path, "rb");
    if (!f) { send_json(fd, 404, "Not Found", "{\"ok\":false,\"err\":\"not found\"}"); return; }
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (len < 0) { fclose(f); send_json(fd, 500, "Internal Server Error", "{\"ok\":false,\"err\":\"read failed\"}"); return; }
    unsigned char *buf = malloc((size_t)len ? (size_t)len : 1);
    if (!buf) { fclose(f); send_json(fd, 500, "Internal Server Error", "{\"ok\":false,\"err\":\"out of memory\"}"); return; }
    if (len > 0 && fread(buf, 1, (size_t)len, f) != (size_t)len) {
        free(buf); fclose(f);
        send_json(fd, 500, "Internal Server Error", "{\"ok\":false,\"err\":\"read failed\"}");
        return;
    }
    fclose(f);
    send_resp(fd, 200, "OK", ctype, buf, (size_t)len);
    free(buf);
}

static void do_status(int fd)
{
    char path[512], json[256];
    struct stat st;
    snprintf(path, sizeof path, "%s/wallpaper.truecolor", g_data);
    if (stat(path, &st) == 0 && S_ISREG(st.st_mode)) {
        snprintf(json, sizeof json,
                 "{\"has_wallpaper\": true, \"size\": %lld, \"mtime\": %lld}",
                 (long long)st.st_size, (long long)st.st_mtime);
    } else {
        snprintf(json, sizeof json,
                 "{\"has_wallpaper\": false, \"size\": 0, \"mtime\": 0}");
    }
    send_json(fd, 200, "OK", json);
}

/* ---- multipart parsing --------------------------------------------- */
/* Returns 0 ok, -1 missing wallpaper field, -2 wrong size, -3 bad form. */

static int handle_upload(int fd, const unsigned char *body, size_t blen,
                         const char *boundary)
{
    /* delimiter is "--" + boundary; parts are separated by "\r\n--boundary" */
    char delim[256], delim_crlf[260];
    snprintf(delim, sizeof delim, "--%s", boundary);
    snprintf(delim_crlf, sizeof delim_crlf, "\r\n--%s", boundary);
    size_t dlen = strlen(delim), dclen = strlen(delim_crlf);

    const unsigned char *wall = NULL; size_t wall_len = 0;
    const unsigned char *prev = NULL; size_t prev_len = 0;

    /* first delimiter must be at the very start */
    if (blen < dlen || memcmp(body, delim, dlen) != 0) return -3;
    const unsigned char *p = body + dlen;

    while (1) {
        /* skip the line ending after the delimiter */
        if (p + 2 <= body + blen && p[0] == '\r' && p[1] == '\n') p += 2;
        else if (p < body + blen && *p == '\n') p += 1;
        else if (p + 2 <= body + blen && p[0] == '-' && p[1] == '-') break; /* --boundary-- : end */

        /* part headers end at blank line */
        const unsigned char *hdr_end = find_mem(p, (size_t)(body + blen - p),
                                                (const unsigned char *)"\r\n\r\n", 4);
        if (!hdr_end) return -3;
        /* find name="..." inside the headers */
        char name[32] = "";
        const unsigned char *np = find_mem(p, (size_t)(hdr_end - p),
                                           (const unsigned char *)"name=\"", 6);
        if (np) {
            const unsigned char *s = np + 6;
            const unsigned char *e = memchr(s, '"', (size_t)(hdr_end - s));
            if (e && (size_t)(e - s) < sizeof name) {
                memcpy(name, s, (size_t)(e - s));
                name[e - s] = '\0';
            }
        }
        const unsigned char *data = hdr_end + 4;
        /* data runs to the next "\r\n--boundary" */
        const unsigned char *next = find_mem(data, (size_t)(body + blen - data),
                                             (const unsigned char *)delim_crlf, dclen);
        if (!next) return -3;
        size_t dlen_part = (size_t)(next - data);
        if (strcmp(name, "wallpaper") == 0) { wall = data; wall_len = dlen_part; }
        else if (strcmp(name, "preview") == 0) { prev = data; prev_len = dlen_part; }
        p = next + dclen;
        if (p + 2 <= body + blen && p[0] == '-' && p[1] == '-') break; /* final -- */
        /* otherwise loop: p is at the start of the next part's headers */
    }

    if (!wall) {
        send_json(fd, 400, "Bad Request",
                  "{\"ok\": false, \"err\": \"missing wallpaper field\"}");
        return -1;
    }
    if (wall_len != RAW_SIZE) {
        char json[256];
        snprintf(json, sizeof json,
                 "{\"ok\": false, \"err\": \"wallpaper must be %d bytes TRUE_COLOR 32bpp, got %zu\"}",
                 RAW_SIZE, wall_len);
        send_json(fd, 400, "Bad Request", json);
        return -2;
    }
    mkdir_p(g_data);
    if (!write_atomic(g_data, "wallpaper.truecolor", wall, wall_len)) {
        send_json(fd, 500, "Internal Server Error",
                  "{\"ok\": false, \"err\": \"cannot write wallpaper.truecolor\"}");
        return -3;
    }
    if (prev && prev_len >= 8 && prev_len < PNG_MAX &&
        memcmp(prev, "\x89PNG\r\n\x1a\n", 8) == 0) {
        write_atomic(g_data, "wallpaper.png", prev, prev_len); /* best effort */
    }
    char json[64];
    snprintf(json, sizeof json, "{\"ok\": true, \"size\": %d}", RAW_SIZE);
    send_json(fd, 200, "OK", json);
    logline("upload ok: %d bytes -> %s/wallpaper.truecolor", RAW_SIZE, g_data);
    return 0;
}

/* ---- one connection ------------------------------------------------- */

static void handle_conn(int fd)
{
    unsigned char hdr[MAX_HDR];
    size_t hlen = 0;
    /* read until end of headers */
    while (hlen < sizeof hdr - 1) {
        ssize_t n = recv(fd, hdr + hlen, sizeof hdr - 1 - hlen, 0);
        if (n < 0) { if (errno == EINTR) continue; return; }
        if (n == 0) return;
        hlen += (size_t)n;
        hdr[hlen] = '\0';
        if (find_mem(hdr, hlen, (const unsigned char *)"\r\n\r\n", 4)) break;
    }
    const unsigned char *hdr_end = find_mem(hdr, hlen, (const unsigned char *)"\r\n\r\n", 4);
    if (!hdr_end) { send_text(fd, 431, "Request Header Fields Too Large", "headers too large"); return; }
    size_t header_len = (size_t)(hdr_end - hdr) + 4;

    /* request line: METHOD PATH HTTP/x */
    char method[16] = "", path[512] = "";
    char *sp1 = strchr((char *)hdr, ' ');
    char *sp2 = sp1 ? strchr(sp1 + 1, ' ') : NULL;
    if (!sp1 || !sp2) { send_text(fd, 400, "Bad Request", "bad request line"); return; }
    size_t mlen = (size_t)(sp1 - (char *)hdr);
    size_t plen = (size_t)(sp2 - (sp1 + 1));
    if (mlen >= sizeof method || plen >= sizeof path) { send_text(fd, 400, "Bad Request", "bad request line"); return; }
    memcpy(method, hdr, mlen); method[mlen] = '\0';
    memcpy(path, sp1 + 1, plen); path[plen] = '\0';
    /* strip query string */
    char *q = strchr(path, '?');
    if (q) *q = '\0';

    /* Content-Length */
    long clen = 0;
    {
        char *h = strcasestr((char *)hdr, "Content-Length:");
        if (h && h < (char *)hdr_end) clen = strtol(h + 15, NULL, 10);
    }
    /* Expect: 100-continue (curl sends it for big POSTs) */
    if (strcasestr((char *)hdr, "Expect: 100-continue"))
        send_all(fd, "HTTP/1.1 100 Continue\r\n\r\n", 25);

    /* body: bytes already read past the headers + the rest */
    if (clen < 0 || clen > MAX_BODY) {
        send_json(fd, 413, "Payload Too Large", "{\"ok\":false,\"err\":\"body too large\"}");
        return;
    }
    size_t have = hlen - header_len;
    unsigned char *body = NULL;
    if (clen > 0) {
        body = malloc((size_t)clen ? (size_t)clen : 1);
        if (!body) { send_json(fd, 500, "Internal Server Error", "{\"ok\":false,\"err\":\"out of memory\"}"); return; }
        if (have > (size_t)clen) have = (size_t)clen;
        memcpy(body, hdr + header_len, have);
        if (!read_exact(fd, body + have, (size_t)clen - have)) { free(body); return; }
    }

    logline("%s %s (%ld bytes)", method, path, clen);

    if (strcmp(method, "GET") == 0) {
        if (strcmp(path, "/") == 0 || strcmp(path, "/index.html") == 0) {
            char fpath[512];
            snprintf(fpath, sizeof fpath, "%s/index.html", g_root);
            serve_file(fd, fpath, "text/html; charset=utf-8");
        } else if (strcmp(path, "/status") == 0) {
            do_status(fd);
        } else if (strcmp(path, "/wallpaper.png") == 0 || strcmp(path, "/preview") == 0) {
            char fpath[512];
            snprintf(fpath, sizeof fpath, "%s/wallpaper.png", g_data);
            serve_file(fd, fpath, "image/png");
        } else {
            send_json(fd, 404, "Not Found", "{\"ok\":false,\"err\":\"unknown path\"}");
        }
    } else if (strcmp(method, "POST") == 0) {
        if (strcmp(path, "/upload") != 0) {
            send_json(fd, 404, "Not Found", "{\"ok\":false,\"err\":\"unknown path\"}");
        } else {
            char *ct = strcasestr((char *)hdr, "Content-Type:");
            char boundary[128] = "";
            if (ct) {
                char *b = strstr(ct, "boundary=");
                if (b) {
                    b += 9;
                    if (*b == '"') b++;
                    size_t i = 0;
                    while (b[i] && b[i] != '"' && b[i] != ';' && b[i] != '\r' && b[i] != '\n' && i < sizeof boundary - 1) {
                        boundary[i] = b[i]; i++;
                    }
                    boundary[i] = '\0';
                }
            }
            if (!boundary[0] || !body) {
                send_json(fd, 400, "Bad Request", "{\"ok\": false, \"err\": \"multipart boundary missing\"}");
            } else {
                handle_upload(fd, body, (size_t)clen, boundary);
            }
        }
    } else {
        send_json(fd, 405, "Method Not Allowed", "{\"ok\":false,\"err\":\"method not allowed\"}");
    }
    free(body);
}

int main(int argc, char **argv)
{
    signal(SIGPIPE, SIG_IGN);
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) g_port = atoi(argv[++i]);
        else if (strcmp(argv[i], "--root") == 0 && i + 1 < argc) g_root = argv[++i];
        else if (strcmp(argv[i], "--data") == 0 && i + 1 < argc) g_data = argv[++i];
        else if (argv[i][0] != '-') g_port = atoi(argv[i]);
        else { fprintf(stderr, "usage: %s [--port 8080] [--root ./www] [--data /data]\n", argv[0]); return 1; }
    }
    mkdir_p(g_data);

    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) { perror("socket"); return 1; }
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    a.sin_port = htons((uint16_t)g_port);
    if (bind(s, (struct sockaddr *)&a, sizeof a) < 0) { perror("bind"); return 1; }
    if (listen(s, 16) < 0) { perror("listen"); return 1; }
    printf("V3s wallpaper server: http://0.0.0.0:%d/  root=%s data=%s\n",
           g_port, g_root, g_data);
    printf("wallpaper goes to %s/wallpaper.truecolor (800x480 TRUE_COLOR 32bpp BGRA)\n", g_data);
    fflush(stdout);
    for (;;) {
        int c = accept(s, NULL, NULL);
        if (c < 0) { if (errno == EINTR) continue; perror("accept"); continue; }
        handle_conn(c);
        close(c);
    }
    return 0;
}
