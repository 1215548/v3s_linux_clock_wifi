/* wallpaper_server.c - V3s wallpaper upload server, pure C, libc only.
 *
 * Replaces server/upload_server.py (board has no python3). Protocol is
 * byte-for-byte the same as the Python server, so www/index.html works
 * unchanged:
 *
 *   GET  /               -> www/index.html (upload page)
 *   GET  /index.html     -> same
 *   GET  /status         -> {"has_wallpaper":bool,"size":int,"mtime":int,
 *                           "orient":"h"|"v","has_h":bool,"has_v":bool,
 *                           "has_apikey":bool}  (v2.6: has_apikey = true
 *                          when <data>/chat.conf holds a non-empty
 *                          api_key= line; the key value is never sent)
 *   POST /apikey         -> v2.6: body api_key=... (form) or
 *                          {"api_key":"..."} (JSON): atomically rewrites
 *                          <data>/chat.conf, preserving every other line
 *                          (base_url, model, ...); -> {"ok":true} or 400.
 *                          The key is never logged or echoed.
 *   GET  /wallpaper.png  -> current preview PNG (404 if none)
 *   GET  /wallpaper.png?orient=v -> portrait preview PNG
 *   GET  /preview        -> same as /wallpaper.png
 *   POST /upload         -> multipart/form-data:
 *        wallpaper = TRUE_COLOR 32bpp BGRA, 800*480*4 = 1536000 bytes
 *        preview   = PNG (optional, must start with PNG magic, < 5 MB)
 *        -> atomic write: <data>/wallpaper.truecolor.tmp then rename()
 *           (the LVGL board program polls mtime every 2 s and reloads)
 *        -> {"ok":true,"size":1536000}  or 400 {"ok":false,"err":"..."}
 *        ?orient=v uploads to <data>/wallpaper_v.truecolor instead
 *        (portrait, 480x800 -- same byte count, shape fixed by the
 *        name); the response adds "orient":"h"|"v".
 *   POST /orient         -> body "orient=h" or "orient=v" (form or
 *        JSON): atomically rewrites <data>/wallpaper/ui.conf with the
 *        new orientation (other lines preserved). The app watches the
 *        file and rotates the home screen within ~200ms.
 *        -> {"ok":true,"orient":"h"|"v"} or 400 on a bad value.
 *
 * v2.3: wallpapers are split by orientation (_h landscape, _v
 * portrait). The staging files are <data>/wallpaper.truecolor (h)
 * and <data>/wallpaper_v.truecolor (v); the CURRENT files the app
 * shows are <data>/wallpaper/current_h.truecolor and
 * current_v.truecolor. The preview PNGs are wallpaper.png / 
 * wallpaper_v.png.
 *
 * Screenshots (24-bit BMP files the board program drops in
 * <data>/screenshots as screenshot_YYYYMMDD_HHMMSS.bmp, with .ppm
 * siblings that are never listed or served):
 *   GET    /screenshots             -> [{"name","size_bytes","mtime"}, ...]
 *                                        BMP files only, newest first
 *   GET    /screenshot?name=<name> -> the BMP file (image/bmp)
 *   DELETE /screenshot?name=<name> -> delete BMP + .ppm sibling,
 *                                      {"ok":true} or error JSON
 *   Screenshot names are validated strictly (only [A-Za-z0-9._-],
 *   must end in .bmp, no '/' or ".."), so no path traversal.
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
#include <dirent.h>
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

/* v2.3: the app's current home orientation, from ui.conf
 * (<data>/wallpaper/ui.conf, written atomically by the app and by
 * POST /orient). 'h' unless the file says orient=1. */
static char read_orient(void)
{
    char path[512];
    snprintf(path, sizeof path, "%s/wallpaper/ui.conf", g_data);
    FILE *f = fopen(path, "r");
    if (!f) return 'h';
    char line[128];
    char o = 'h';
    while (fgets(line, sizeof line, f)) {
        int v;
        if (sscanf(line, "orient=%d", &v) == 1 && v == 1) o = 'v';
    }
    fclose(f);
    return o;
}

/* v2.6: forward declarations -- do_status calls chat_has_apikey (defined
 * just below) and do_apikey calls url_decode (defined in the screenshots
 * section further down). */
static bool chat_has_apikey(void);
static bool wx_has_key(void);   /* v2.11: weather.conf api_key check */
static bool url_decode(char *s);

static void do_status(int fd)
{
    char path[512], json[512];
    struct stat st;
    char orient = read_orient();
    /* has_h / has_v: whether a CURRENT wallpaper exists per orientation */
    int has_h = 0, has_v = 0;
    snprintf(path, sizeof path, "%s/wallpaper/current_h.truecolor", g_data);
    if (stat(path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size == RAW_SIZE) has_h = 1;
    snprintf(path, sizeof path, "%s/wallpaper/current_v.truecolor", g_data);
    if (stat(path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size == RAW_SIZE) has_v = 1;
    /* v2.6: has_apikey -- the page shows 已保存/未设置 from this alone;
     * the key value itself is never sent, logged or echoed anywhere. */
    int has_apikey = chat_has_apikey();
    /* v2.11: has_weatherkey -- same rule for the weather key. */
    int has_weatherkey = wx_has_key();
    /* has_wallpaper / size / mtime describe the ACTIVE orientation's
     * CURRENT (what the home screen shows). */
    snprintf(path, sizeof path, "%s/wallpaper/current_%c.truecolor", g_data, orient);
    if (stat(path, &st) == 0 && S_ISREG(st.st_mode)) {
        snprintf(json, sizeof json,
                 "{\"has_wallpaper\": true, \"size\": %lld, \"mtime\": %lld, \"orient\": \"%c\", \"has_h\": %s, \"has_v\": %s, \"has_apikey\": %s, \"has_weatherkey\": %s}",
                 (long long)st.st_size, (long long)st.st_mtime, orient,
                 has_h ? "true" : "false", has_v ? "true" : "false",
                 has_apikey ? "true" : "false",
                 has_weatherkey ? "true" : "false");
    } else {
        snprintf(json, sizeof json,
                 "{\"has_wallpaper\": false, \"size\": 0, \"mtime\": 0, \"orient\": \"%c\", \"has_h\": %s, \"has_v\": %s, \"has_apikey\": %s, \"has_weatherkey\": %s}",
                 orient, has_h ? "true" : "false", has_v ? "true" : "false",
                 has_apikey ? "true" : "false",
                 has_weatherkey ? "true" : "false");
    }
    send_json(fd, 200, "OK", json);
}

/* v2.6: true when <data>/chat.conf holds a non-empty api_key= line.
 * Only the boolean is ever exposed (GET /status); the value stays
 * on disk. v3s_chat reads the same file (env CHAT_API_KEY wins). */
static bool chat_has_apikey(void)
{
    char path[512];
    snprintf(path, sizeof path, "%s/chat.conf", g_data);
    FILE *f = fopen(path, "r");
    if (!f) return false;
    char line[512];
    bool found = false;
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, "api_key=", 8) != 0) continue;
        for (const char *p = line + 8; *p; p++) {
            if (*p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') { found = true; break; }
        }
        break;
    }
    fclose(f);
    return found;
}

/* v2.11: shared key extraction for /apikey and /weatherkey.
 * Body: api_key=<value> (form, URL-encoded) or {"api_key":"..."} (JSON).
 * Returns 0 ok, -1 empty/missing, -2 too long. The key is trimmed and
 * NUL-terminated. The stepwise JSON walk is the v2.6 fix: the old code
 * skipped only space/tab/':' and landed on the ':' itself, storing ":"
 * as the key. */
static int extract_key(const unsigned char *body, size_t blen,
                       char *key, size_t key_sz)
{
    int too_long = 0;
    key[0] = '\0';
    if (body && blen) {
        /* JSON form first: {"api_key":"..."} -- tolerant parse, same
         * style as do_orient (find the key, take the quoted value). */
        const unsigned char *p = find_mem(body, blen, (const unsigned char *)"api_key", 7);
        if (p && p + 7 < body + blen) {
            const unsigned char *q = p + 7;
            while (q < body + blen && (*q == ' ' || *q == '\t')) q++;
            if (q < body + blen && *q == '"') q++;
            while (q < body + blen && (*q == ' ' || *q == '\t')) q++;
            if (q < body + blen && *q == ':') q++;
            while (q < body + blen && (*q == ' ' || *q == '\t')) q++;
            if (q < body + blen && *q == '"') {
                q++;
                const unsigned char *e = memchr(q, '"', (size_t)(body + blen - q));
                if (e && (size_t)(e - q) < key_sz) {
                    memcpy(key, q, (size_t)(e - q));
                    key[e - q] = '\0';
                } else if (e) {
                    too_long = 1;
                }
            }
        }
        if (!key[0]) {
            /* form: api_key=<value> -- value is URL-encoded */
            const unsigned char *eq = find_mem(body, blen, (const unsigned char *)"api_key=", 8);
            if (eq) {
                const unsigned char *s = eq + 8;
                const unsigned char *e = s;
                while (e < body + blen && *e != '&') e++;
                if ((size_t)(e - s) < key_sz) {
                    memcpy(key, s, (size_t)(e - s));
                    key[e - s] = '\0';
                    if (!url_decode(key)) key[0] = '\0';
                } else {
                    too_long = 1;
                }
            }
        }
    }
    /* trim whitespace on both ends */
    {
        char *b = key, *e = key + strlen(key);
        while (e > b && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) *--e = '\0';
        while (*b == ' ' || *b == '\t' || *b == '\r' || *b == '\n') b++;
        if (b != key) memmove(key, b, strlen(b) + 1);
    }
    if (too_long) return -2;
    if (!key[0]) return -1;
    if (strlen(key) > 256) return -2;
    return 0;
}

/* v2.11: shared atomic conf write for /apikey and /weatherkey. The
 * api_key= line is replaced in place (or appended); every other line
 * is copied verbatim. Returns 0 ok, -1 on write/rename failure. */
static int save_key_conf(const char *confpath, const char *key)
{
    char tmp[520];
    FILE *o, *f;
    int replaced = 0;
    snprintf(tmp, sizeof tmp, "%s.tmp", confpath);
    o = fopen(tmp, "w");
    if (!o) return -1;
    f = fopen(confpath, "r");
    if (f) {
        char line[1024];
        while (fgets(line, sizeof line, f)) {
            if (strncmp(line, "api_key=", 8) == 0) {
                fprintf(o, "api_key=%s\n", key);
                replaced = 1;
            } else {
                fputs(line, o);
            }
        }
        fclose(f);
    }
    if (!replaced) fprintf(o, "api_key=%s\n", key);
    if (fclose(o) != 0) { unlink(tmp); return -1; }
    if (rename(tmp, confpath) != 0) { unlink(tmp); return -1; }
    return 0;
}

/* v2.6: POST /apikey -- save the SiliconFlow chat key to <data>/chat.conf.
 * The key is never logged or echoed: the response is just {"ok":true}. */
static void do_apikey(int fd, const unsigned char *body, size_t blen)
{
    char key[257];
    char confpath[512];
    int rc = extract_key(body, blen, key, sizeof key);
    if (rc == -2) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"err\":\"api_key too long\"}");
        return;
    }
    if (rc != 0) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"err\":\"api_key must not be empty\"}");
        return;
    }
    mkdir_p(g_data);
    snprintf(confpath, sizeof confpath, "%s/chat.conf", g_data);
    if (save_key_conf(confpath, key) != 0) {
        send_json(fd, 500, "Internal Server Error", "{\"ok\":false,\"err\":\"cannot write chat.conf\"}");
        return;
    }
    send_json(fd, 200, "OK", "{\"ok\":true}");
    logline("apikey saved to chat.conf (key value never logged)");
}

/* v2.11: POST /weatherkey -- save the QWeather key to <data>/weather.conf.
 * Same body shapes and rules as /apikey (shared extract_key /
 * save_key_conf above). The weather app re-reads weather.conf on
 * every refresh, so the new key takes effect without restarting it.
 * The key is never logged or echoed. */
static void do_weatherkey(int fd, const unsigned char *body, size_t blen)
{
    char key[257];
    char confpath[512];
    int rc = extract_key(body, blen, key, sizeof key);
    if (rc == -2) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"err\":\"api_key too long\"}");
        return;
    }
    if (rc != 0) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"err\":\"api_key must not be empty\"}");
        return;
    }
    mkdir_p(g_data);
    snprintf(confpath, sizeof confpath, "%s/weather.conf", g_data);
    if (save_key_conf(confpath, key) != 0) {
        send_json(fd, 500, "Internal Server Error", "{\"ok\":false,\"err\":\"cannot write weather.conf\"}");
        return;
    }
    send_json(fd, 200, "OK", "{\"ok\":true}");
    logline("weatherkey saved to weather.conf (key value never logged)");
}

/* v2.11: true when <data>/weather.conf holds a non-empty api_key= line.
 * Only the boolean is ever exposed (GET /status); the value stays
 * on disk. The weather app reads the same file. */
static bool wx_has_key(void)
{
    char path[512];
    snprintf(path, sizeof path, "%s/weather.conf", g_data);
    FILE *f = fopen(path, "r");
    if (!f) return false;
    char line[512];
    bool found = false;
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, "api_key=", 8) != 0) continue;
        for (const char *p = line + 8; *p; p++) {
            if (*p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') { found = true; break; }
        }
        break;
    }
    fclose(f);
    return found;
}


/* ---- screenshots ----------------------------------------------------- */
/* Files live in <data>/screenshots as screenshot_YYYYMMDD_HHMMSS.bmp
 * (24-bit BMP, ~1.15 MB) with .ppm siblings that must never be listed
 * or served. */

#define SHOT_DIR_SUFFIX "/screenshots"

static void shot_dir(char *buf, size_t n)
{
    snprintf(buf, n, "%s%s", g_data, SHOT_DIR_SUFFIX);
}

/* Strict screenshot-name validation: only [A-Za-z0-9._-], no '/', must
 * end in ".bmp", and must not contain ".." anywhere. A name passing
 * this can only name a plain file directly inside the screenshots dir,
 * so no traversal is possible even before the path is built. */
static bool valid_shot_name(const char *name)
{
    size_t n = strlen(name);
    if (n < 5 || n > 128) return false;            /* at least "a.bmp" */
    if (strcmp(name + n - 4, ".bmp") != 0) return false;
    if (strstr(name, "..")) return false;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)name[i];
        if (!(isalnum(c) || c == '.' || c == '_' || c == '-')) return false;
    }
    return true;
}

/* URL-decode one query value in place (handles %XX and '+').
 * Returns false if a %00 is decoded: a NUL byte would truncate the
 * C string and let "x.bmp%00.png" pass as "x.bmp", so reject it. */
static bool url_decode(char *s)
{
    char *r = s, *w = s;
    while (*r) {
        if (*r == '%' && isxdigit((unsigned char)r[1]) && isxdigit((unsigned char)r[2])) {
            char hex[3] = { r[1], r[2], '\0' };
            char c = (char)strtol(hex, NULL, 16);
            if (c == '\0') return false;
            *w++ = c;
            r += 3;
        } else if (*r == '+') {
            *w++ = ' ';
            r++;
        } else {
            *w++ = *r++;
        }
    }
    *w = '\0';
    return true;
}

/* Get the value of key=... from a raw query string ("a=1&b=2").
 * Returns false when the key is absent. */
static bool query_param(const char *query, const char *key, char *out, size_t outn)
{
    if (!query || !*query) return false;
    size_t klen = strlen(key);
    const char *p = query;
    while (*p) {
        const char *amp = strchr(p, '&');
        size_t len = amp ? (size_t)(amp - p) : strlen(p);
        if (len > klen && strncmp(p, key, klen) == 0 && p[klen] == '=') {
            size_t vlen = len - klen - 1;
            if (vlen >= outn) return false;
            memcpy(out, p + klen + 1, vlen);
            out[vlen] = '\0';
            if (!url_decode(out)) return false;
            return true;
        }
        if (!amp) break;
        p = amp + 1;
    }
    return false;
}

struct shot_entry {
    char name[256];
    long long size;
    long long mtime;
};

static int cmp_shot(const void *a, const void *b)
{
    const struct shot_entry *x = a, *y = b;
    if (y->mtime != x->mtime) return y->mtime < x->mtime ? -1 : 1;
    return strcmp(y->name, x->name); /* newest first; name breaks ties */
}

static void do_screenshots(int fd)
{
    char dir[512];
    shot_dir(dir, sizeof dir);
    DIR *d = opendir(dir);
    if (!d) { send_json(fd, 200, "OK", "[]"); return; } /* no dir yet: empty list */

    struct shot_entry *list = NULL;
    size_t count = 0, cap = 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        const char *nm = de->d_name;
        size_t n = strlen(nm);
        if (n < 5 || strcmp(nm + n - 4, ".bmp") != 0) continue; /* BMP only, .ppm excluded */
        char path[768];
        snprintf(path, sizeof path, "%s/%s", dir, nm);
        struct stat st;
        if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) continue;
        if (count == cap) {
            cap = cap ? cap * 2 : 32;
            list = realloc(list, cap * sizeof *list);
            if (!list) { closedir(d); send_json(fd, 500, "Internal Server Error", "{\"ok\":false,\"err\":\"out of memory\"}"); return; }
        }
        snprintf(list[count].name, sizeof list[count].name, "%s", nm);
        list[count].size = (long long)st.st_size;
        list[count].mtime = (long long)st.st_mtime;
        count++;
    }
    closedir(d);
    qsort(list, count, sizeof *list, cmp_shot);

    /* stream the JSON array out (names are %-safe: escape " and \ anyway) */
    const char *hdr = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                      "Cache-Control: no-cache\r\nConnection: close\r\n\r\n";
    send_all(fd, hdr, strlen(hdr));
    send_all(fd, "[", 1);
    for (size_t i = 0; i < count; i++) {
        char item[512], esc[256];
        size_t e = 0;
        for (size_t j = 0; list[i].name[j] && e < sizeof esc - 2; j++) {
            if (list[i].name[j] == '"' || list[i].name[j] == '\\') esc[e++] = '\\';
            esc[e++] = list[i].name[j];
        }
        esc[e] = '\0';
        int n = snprintf(item, sizeof item,
                         "%s{\"name\":\"%s\",\"size_bytes\":%lld,\"mtime\":%lld}",
                         i ? "," : "", esc, list[i].size, list[i].mtime);
        send_all(fd, item, (size_t)n);
    }
    send_all(fd, "]", 1);
    free(list);
}

/* Shared validation + path build for GET/DELETE /screenshot.
 * Returns 0 ok (path filled), -1 bad name (400), -2 not found (404). */
static int shot_path(const char *name, char *path, size_t n)
{
    if (!name || !valid_shot_name(name)) return -1;
    char dir[512];
    shot_dir(dir, sizeof dir);
    snprintf(path, n, "%s/%s", dir, name);
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return -2;
    return 0;
}

static void do_screenshot_get(int fd, const char *query)
{
    char name[256];
    if (!query_param(query, "name", name, sizeof name)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"err\":\"missing name\"}");
        return;
    }
    char path[768];
    int rc = shot_path(name, path, sizeof path);
    if (rc == -1) { send_json(fd, 400, "Bad Request", "{\"ok\":false,\"err\":\"invalid name\"}"); return; }
    if (rc == -2) { send_json(fd, 404, "Not Found", "{\"ok\":false,\"err\":\"screenshot not found\"}"); return; }
    serve_file(fd, path, "image/bmp");
}

static void do_screenshot_delete(int fd, const char *query)
{
    char name[256];
    if (!query_param(query, "name", name, sizeof name)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"err\":\"missing name\"}");
        return;
    }
    char path[768];
    int rc = shot_path(name, path, sizeof path);
    if (rc == -1) { send_json(fd, 400, "Bad Request", "{\"ok\":false,\"err\":\"invalid name\"}"); return; }
    if (rc == -2) { send_json(fd, 404, "Not Found", "{\"ok\":false,\"err\":\"screenshot not found\"}"); return; }
    if (unlink(path) != 0) {
        send_json(fd, 500, "Internal Server Error", "{\"ok\":false,\"err\":\"delete failed\"}");
        return;
    }
    /* delete the .ppm sibling too, if one is there (best effort) */
    char ppm[768];
    snprintf(ppm, sizeof ppm, "%s", path);
    size_t n = strlen(ppm);
    memcpy(ppm + n - 4, ".ppm", 4);
    unlink(ppm);
    send_json(fd, 200, "OK", "{\"ok\":true}");
    logline("screenshot deleted: %s", name);
}

/* ---- multipart parsing --------------------------------------------- */
/* Returns 0 ok, -1 missing wallpaper field, -2 wrong size, -3 bad form. */

/* v2.3: POST /orient -- body "orient=h" or "orient=v" (form or
 * JSON). Atomically rewrites <data>/wallpaper/ui.conf with the new
 * orientation, preserving time_pos / shot_hide. The app watches the
 * file's mtime and rotates within ~200ms. */
static void do_orient(int fd, const unsigned char *body, size_t blen)
{
    /* tolerant parse: find "orient", then the first 'h' or 'v' after
     * it (covers orient=v, orient="v", {"orient":"v"}). */
    int orient = -1;
    if (body && blen) {
        const unsigned char *p = find_mem(body, blen, (const unsigned char *)"orient", 6);
        if (p) {
            for (const unsigned char *q = p + 6; q < body + blen; q++) {
                if (*q == 'h' || *q == 'v') { orient = (*q == 'v') ? 1 : 0; break; }
                if (*q == '&' || *q == ',' || *q == '}') break;
            }
        }
    }
    if (orient < 0) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"err\":\"orient must be h or v\"}");
        return;
    }
    char uipath[512];
    snprintf(uipath, sizeof uipath, "%s/wallpaper/ui.conf", g_data);
    int time_pos = 1, shot_hide = 1;   /* app defaults, when no file yet */
    FILE *f = fopen(uipath, "r");
    if (f) {
        char line[128];
        while (fgets(line, sizeof line, f)) {
            int v;
            if (sscanf(line, "time_pos=%d", &v) == 1 && v >= 0 && v <= 4) time_pos = v;
            else if (sscanf(line, "shot_hide=%d", &v) == 1 && (v == 0 || v == 1)) shot_hide = v;
        }
        fclose(f);
    }
    char tmp[520];
    snprintf(tmp, sizeof tmp, "%s.tmp", uipath);
    FILE *o = fopen(tmp, "w");
    if (!o) {
        send_json(fd, 500, "Internal Server Error", "{\"ok\":false,\"err\":\"cannot write ui.conf\"}");
        return;
    }
    fprintf(o, "time_pos=%d\nshot_hide=%d\norient=%d\n", time_pos, shot_hide, orient);
    if (fclose(o) != 0) { unlink(tmp); send_json(fd, 500, "Internal Server Error", "{\"ok\":false,\"err\":\"cannot write ui.conf\"}"); return; }
    if (rename(tmp, uipath) != 0) {
        unlink(tmp);
        send_json(fd, 500, "Internal Server Error", "{\"ok\":false,\"err\":\"cannot write ui.conf\"}");
        return;
    }
    char json[64];
    snprintf(json, sizeof json, "{\"ok\":true,\"orient\":\"%c\"}", orient ? 'v' : 'h');
    send_json(fd, 200, "OK", json);
    logline("orient set to %c (ui.conf rewritten)", orient ? 'v' : 'h');
}

static int handle_upload(int fd, const unsigned char *body, size_t blen,
                         const char *boundary, const char *query)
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
    /* v2.3: ?orient=v stages to wallpaper_v.truecolor (portrait,
     * 480x800 -- same 1,536,000 bytes, shape fixed by the name);
     * landscape keeps the legacy wallpaper.truecolor. The preview
     * PNG is per-orientation too (wallpaper_v.png). */
    int portrait = 0;
    {
        char ov[8] = "";
        if (query_param(query, "orient", ov, sizeof ov) && strcmp(ov, "v") == 0)
            portrait = 1;
    }
    const char *stage = portrait ? "wallpaper_v.truecolor" : "wallpaper.truecolor";
    const char *pngname = portrait ? "wallpaper_v.png" : "wallpaper.png";
    if (!write_atomic(g_data, stage, wall, wall_len)) {
        send_json(fd, 500, "Internal Server Error",
                  "{\"ok\": false, \"err\": \"cannot write wallpaper.truecolor\"}");
        return -3;
    }
    if (prev && prev_len >= 8 && prev_len < PNG_MAX &&
        memcmp(prev, "\x89PNG\r\n\x1a\n", 8) == 0) {
        write_atomic(g_data, pngname, prev, prev_len); /* best effort */
    }
    char json[64];
    snprintf(json, sizeof json, "{\"ok\": true, \"size\": %d, \"orient\": \"%c\"}", RAW_SIZE, portrait ? 'v' : 'h');
    send_json(fd, 200, "OK", json);
    logline("upload ok: %d bytes -> %s/%s", RAW_SIZE, g_data, stage);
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
    /* split off the query string (kept: /screenshot needs ?name=...) */
    char query[512] = "";
    char *q = strchr(path, '?');
    if (q) {
        snprintf(query, sizeof query, "%s", q + 1);
        *q = '\0';
    }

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
            /* v2.3: ?orient=v serves the portrait preview PNG */
            char ov[8] = "";
            const char *pngname = "wallpaper.png";
            if (query_param(query, "orient", ov, sizeof ov) && strcmp(ov, "v") == 0)
                pngname = "wallpaper_v.png";
            char fpath[512];
            snprintf(fpath, sizeof fpath, "%s/%s", g_data, pngname);
            serve_file(fd, fpath, "image/png");
        } else if (strcmp(path, "/screenshots") == 0) {
            do_screenshots(fd);
        } else if (strcmp(path, "/screenshot") == 0) {
            do_screenshot_get(fd, query);
        } else {
            send_json(fd, 404, "Not Found", "{\"ok\":false,\"err\":\"unknown path\"}");
        }
    } else if (strcmp(method, "DELETE") == 0) {
        if (strcmp(path, "/screenshot") == 0) {
            do_screenshot_delete(fd, query);
        } else {
            send_json(fd, 404, "Not Found", "{\"ok\":false,\"err\":\"unknown path\"}");
        }
    } else if (strcmp(method, "POST") == 0) {
        if (strcmp(path, "/orient") == 0) {
            /* v2.3: body "orient=h|v" (form or JSON) -- see do_orient */
            do_orient(fd, body, (size_t)clen);
        } else if (strcmp(path, "/apikey") == 0) {
            /* v2.6: body api_key=... (form) or {"api_key":"..."} -- see do_apikey */
            do_apikey(fd, body, (size_t)clen);
        } else if (strcmp(path, "/weatherkey") == 0) {
            /* v2.11: body api_key=... (form) or {"api_key":"..."} -- see do_weatherkey */
            do_weatherkey(fd, body, (size_t)clen);
        } else if (strcmp(path, "/upload") == 0) {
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
                handle_upload(fd, body, (size_t)clen, boundary, query);
            }
        } else {
            send_json(fd, 404, "Not Found", "{\"ok\":false,\"err\":\"unknown path\"}");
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
    printf("wallpaper goes to %s/wallpaper.truecolor (800x480) or %s/wallpaper_v.truecolor (480x800)\n", g_data, g_data);
    fflush(stdout);
    for (;;) {
        int c = accept(s, NULL, NULL);
        if (c < 0) { if (errno == EINTR) continue; perror("accept"); continue; }
        handle_conn(c);
        close(c);
    }
    return 0;
}
