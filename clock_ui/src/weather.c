/* weather.c -- v2.11: QWeather (和风天气) data layer.
 *
 * Three GETs per refresh (dedicated host, key= auth): now / 24h / 7d.
 * Transport mirrors chat.c (libcurl, worker pthread, lv_async_call
 * back to the LVGL thread); JSON via vendored jsmn. The board clock
 * must be sane for HTTPS (v2.5 NTP-on-connect covers it); no -k.
 * v2.11.1: QWeather's edge returns Content-Encoding: gzip
 * unconditionally (curl-proven: no Accept-Encoding -> gzip;
 * Accept-Encoding: identity -> gzip). Our static libcurl was built
 * without zlib, so CURLOPT_ACCEPT_ENCODING cannot help -- wx_http_get
 * sniffs the gzip magic and inflates with zlib (inflateInit2(47)).
 * windScale is kept as a string ("2" or "1-3") so the display never
 * has to guess. Free quota: 3 calls per refresh, 30-min interval
 * ~= 144/day; code 402 (quota exhausted) is shown plainly.
 */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <limits.h>
#include <curl/curl.h>
#include <zlib.h>
#include <pthread.h>
#include "common.h"
#include "weather.h"
#include "wx_cities.h"
#include "ui_weather.h"
#define JSMN_HEADER
#include "jsmn.h"

/* jsmn token budget: the 7d body is ~3.5 KB / ~400 tokens; 1024 is
 * comfortable headroom (16 KB on the worker stack). */
#define WX_TOKENS 1024
#define WX_RESP_CAP (256 * 1024)

static wx_cfg_t g_wx_cfg;
static wx_data_t g_wx_data;
static char g_wx_last_err[256] = "";
static int g_wx_busy = 0;
static time_t g_wx_last_auto = 0;
static int g_wx_inited = 0;

/* ---------------- config ---------------- */

void wx_default_config(wx_cfg_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    snprintf(cfg->api_host, sizeof(cfg->api_host), "%s", WX_DEFAULT_HOST);
    snprintf(cfg->province, sizeof(cfg->province), "%s", WX_DEFAULT_PROV);
    snprintf(cfg->city, sizeof(cfg->city), "%s", WX_DEFAULT_CITY);
    snprintf(cfg->city_id, sizeof(cfg->city_id), "%s", WX_DEFAULT_CITY_ID);
    cfg->auto_min = WX_DEFAULT_AUTO_MIN;
}

static void wx_trim(char *s)
{
    size_t n;
    char *p = s;
    while (*p && isspace((unsigned char)*p)) p++;
    if (p != s) memmove(s, p, strlen(p) + 1);
    n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1])) s[--n] = '\0';
}

static void wx_set_str(char *dst, size_t dst_sz, const char *v)
{
    if (v) snprintf(dst, dst_sz, "%s", v);
}

int wx_load_config(wx_cfg_t *cfg)
{
    FILE *f;
    char line[1024];
    const char *e;
    if (!cfg) return -1;
    f = fopen(WX_CONF_PATH, "r");
    if (!f) goto env_only;
    while (fgets(line, sizeof(line), f)) {
        char *eq, *k, *v;
        wx_trim(line);
        if (!line[0] || line[0] == '#') continue;
        eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        k = line; v = eq + 1;
        wx_trim(k); wx_trim(v);
        if ((v[0] == '"' || v[0] == '\'') && v[0] == v[strlen(v) - 1] && strlen(v) >= 2) {
            v[strlen(v) - 1] = '\0';
            v++;
        }
        if (!strcmp(k, "api_host"))    wx_set_str(cfg->api_host, sizeof(cfg->api_host), v);
        else if (!strcmp(k, "api_key")) wx_set_str(cfg->api_key, sizeof(cfg->api_key), v);
        else if (!strcmp(k, "province")) wx_set_str(cfg->province, sizeof(cfg->province), v);
        else if (!strcmp(k, "city"))     wx_set_str(cfg->city, sizeof(cfg->city), v);
        else if (!strcmp(k, "location_id")) wx_set_str(cfg->city_id, sizeof(cfg->city_id), v);
        else if (!strcmp(k, "auto_min")) cfg->auto_min = atoi(v);
    }
    fclose(f);
env_only:
    /* host-test overrides only (mock server); the board sets no env. */
    e = getenv("WX_API_KEY");  if (e && e[0]) wx_set_str(cfg->api_key, sizeof(cfg->api_key), e);
    e = getenv("WX_API_HOST"); if (e && e[0]) wx_set_str(cfg->api_host, sizeof(cfg->api_host), e);
    return f ? 0 : -1;
}

int wx_save_config(const wx_cfg_t *cfg)
{
    char tmp[512];
    FILE *o, *f;
    if (!cfg) return -1;
    /* /data/weather must exist (cache lives there too) */
    {
        char dir[512];
        snprintf(dir, sizeof(dir), "%s", WX_CACHE_PATH);
        char *slash = strrchr(dir, '/');
        if (slash) *slash = '\0';
        /* mkdir -p, one level is enough (/data exists) */
        mkdir(dir, 0755);
    }
    snprintf(tmp, sizeof(tmp), "%s.tmp", WX_CONF_PATH);
    o = fopen(tmp, "w");
    if (!o) return -1;
    fprintf(o, "api_host=%s\n", cfg->api_host);
    fprintf(o, "api_key=%s\n", cfg->api_key);
    fprintf(o, "province=%s\n", cfg->province);
    fprintf(o, "city=%s\n", cfg->city);
    fprintf(o, "location_id=%s\n", cfg->city_id);
    fprintf(o, "auto_min=%d\n", cfg->auto_min);
    /* keep any unknown lines the user added by hand (same pattern as
     * the web server's /apikey writer: replace in place, copy rest). */
    f = fopen(WX_CONF_PATH, "r");
    if (f) {
        char line[1024];
        while (fgets(line, sizeof(line), f)) {
            char key[64];
            if (sscanf(line, "%63[^=]=", key) == 1 &&
                (strcmp(key, "api_host") == 0 || strcmp(key, "api_key") == 0 ||
                 strcmp(key, "province") == 0 || strcmp(key, "city") == 0 ||
                 strcmp(key, "location_id") == 0 || strcmp(key, "auto_min") == 0))
                continue;
            fputs(line, o);
        }
        fclose(f);
    }
    if (fclose(o) != 0) return -1;
    return rename(tmp, WX_CONF_PATH);
}

const wx_cfg_t *wx_config(void) { return &g_wx_cfg; }

void wx_reload_config(void)
{
    wx_cfg_t cfg;
    wx_default_config(&cfg);
    wx_load_config(&cfg);
    pthread_mutex_lock(&g_lock);
    g_wx_cfg = cfg;
    pthread_mutex_unlock(&g_lock);
}

/* ---------------- city table ---------------- */

int wx_province_count(void) { return WX_PROV_COUNT; }

const char *wx_province_name(int idx)
{
    if (idx < 0 || idx >= WX_PROV_COUNT) return "";
    return wx_provinces[idx].prov;
}

int wx_province_city_count(int prov_idx)
{
    if (prov_idx < 0 || prov_idx >= WX_PROV_COUNT) return 0;
    return wx_provinces[prov_idx].n;
}

const char *wx_province_city_name(int prov_idx, int city_idx)
{
    if (prov_idx < 0 || prov_idx >= WX_PROV_COUNT) return "";
    if (city_idx < 0 || city_idx >= wx_provinces[prov_idx].n) return "";
    return wx_provinces[prov_idx].cities[city_idx].city;
}

const char *wx_province_city_id(int prov_idx, int city_idx)
{
    if (prov_idx < 0 || prov_idx >= WX_PROV_COUNT) return "";
    if (city_idx < 0 || city_idx >= wx_provinces[prov_idx].n) return "";
    return wx_provinces[prov_idx].cities[city_idx].id;
}

int wx_find_province(const char *prov)
{
    int i;
    if (!prov) return -1;
    for (i = 0; i < WX_PROV_COUNT; i++)
        if (strcmp(wx_provinces[i].prov, prov) == 0) return i;
    return -1;
}

int wx_find_city(int prov_idx, const char *city_id)
{
    int i;
    if (prov_idx < 0 || prov_idx >= WX_PROV_COUNT || !city_id) return -1;
    for (i = 0; i < wx_provinces[prov_idx].n; i++)
        if (strcmp(wx_provinces[prov_idx].cities[i].id, city_id) == 0) return i;
    return -1;
}

/* ---------------- jsmn helpers ---------------- */

/* index just past token i's subtree (jsmn object size = pairs, array size = elems) */
static int js_skip(const jsmntok_t *toks, int n, int i)
{
    int end, count, k;
    if (i >= n) return n;
    end = i + 1;
    if (toks[i].type != JSMN_OBJECT && toks[i].type != JSMN_ARRAY) return end;
    count = toks[i].size;
    if (toks[i].type == JSMN_OBJECT) count *= 2;
    for (k = 0; k < count; k++) end = js_skip(toks, n, end);
    return end;
}

static int js_eq(const char *js, const jsmntok_t *t, const char *s)
{
    size_t len = strlen(s);
    return t->type == JSMN_STRING && (size_t)(t->end - t->start) == len &&
           strncmp(js + t->start, s, len) == 0;
}

/* value token index of `key` inside object token `obj` (depth 1), -1 if absent */
static int js_obj_get(const char *js, const jsmntok_t *toks, int n, int obj, const char *key)
{
    int i, k;
    if (obj < 0 || obj >= n || toks[obj].type != JSMN_OBJECT) return -1;
    i = obj + 1;
    for (k = 0; k < toks[obj].size; k++) {
        int v;
        if (i >= n) return -1;
        v = i + 1;
        if (v < n && js_eq(js, &toks[i], key)) return v;
        i = js_skip(toks, n, v);
    }
    return -1;
}

static int js_get_str(const char *js, const jsmntok_t *toks, int n, int obj,
                      const char *key, char *out, size_t out_n)
{
    int v = js_obj_get(js, toks, n, obj, key);
    int len;
    if (v < 0 || toks[v].type != JSMN_STRING) return -1;
    len = toks[v].end - toks[v].start;
    if ((size_t)len >= out_n) len = (int)out_n - 1;
    memcpy(out, js + toks[v].start, (size_t)len);
    out[len] = '\0';
    return 0;
}

/* v2.11 fix: scalar numbers arrive in two shapes -- JSON strings
 * ("28", the QWeather API shape) and bare numbers (28, the cache
 * shape written by wx_cache_save with %d). The old code delegated to
 * js_get_str, which only accepts JSMN_STRING, so every scalar in the
 * cache (temp/feels_like/humidity/precip) silently loaded as 0 and
 * the offline screen showed 0°C. Accept both token types here;
 * js_get_str itself stays string-only (it guards real string
 * fields). */
static int js_get_int(const char *js, const jsmntok_t *toks, int n, int obj,
                      const char *key, int *out)
{
    int v = js_obj_get(js, toks, n, obj, key);
    char tmp[32];
    int len;
    if (v < 0) return -1;
    if (toks[v].type != JSMN_STRING && toks[v].type != JSMN_PRIMITIVE) return -1;
    len = toks[v].end - toks[v].start;
    if (len >= (int)sizeof(tmp)) len = (int)sizeof(tmp) - 1;
    memcpy(tmp, js + toks[v].start, (size_t)len);
    tmp[len] = '\0';
    *out = atoi(tmp);
    return 0;
}

static int js_get_double(const char *js, const jsmntok_t *toks, int n, int obj,
                         const char *key, double *out)
{
    int v = js_obj_get(js, toks, n, obj, key);
    char tmp[32];
    int len;
    if (v < 0) return -1;
    if (toks[v].type != JSMN_STRING && toks[v].type != JSMN_PRIMITIVE) return -1;
    len = toks[v].end - toks[v].start;
    if (len >= (int)sizeof(tmp)) len = (int)sizeof(tmp) - 1;
    memcpy(tmp, js + toks[v].start, (size_t)len);
    tmp[len] = '\0';
    *out = atof(tmp);
    return 0;
}

/* parse the body; on success *root_out is the root object token index.
 * Returns 0 ok, -1 malformed. */
static int js_parse(const char *body, jsmntok_t *toks, int ntoks, int *root_out)
{
    jsmn_parser p;
    int n;
    jsmn_init(&p);
    n = jsmn_parse(&p, body, strlen(body), toks, (unsigned int)ntoks);
    if (n < 0 || n < 1 || toks[0].type != JSMN_OBJECT) return -1;
    *root_out = 0;
    return n;
}

/* read the top-level "code" field ("200" normally); "" when absent */
static void js_code(const char *body, const jsmntok_t *toks, int n,
                    char *code_out, size_t code_n)
{
    if (js_get_str(body, toks, n, 0, "code", code_out, code_n) != 0)
        snprintf(code_out, code_n, "?");
}

int wx_parse_now(const char *body, wx_data_t *d, char *code_out, size_t code_n)
{
    jsmntok_t toks[WX_TOKENS];
    int n, root, now;
    n = js_parse(body, toks, WX_TOKENS, &root);
    if (n < 0) return -1;
    js_code(body, toks, n, code_out, code_n);
    if (strcmp(code_out, "200") != 0) return -2;
    now = js_obj_get(body, toks, n, root, "now");
    if (now < 0) return -1;
    if (js_get_int(body, toks, n, now, "temp", &d->temp) != 0) return -1;
    if (js_get_str(body, toks, n, now, "text", d->cond, sizeof(d->cond)) != 0) return -1;
    js_get_int(body, toks, n, now, "feelsLike", &d->feels_like);
    js_get_int(body, toks, n, now, "humidity", &d->humidity);
    js_get_str(body, toks, n, now, "windDir", d->wind_dir, sizeof(d->wind_dir));
    js_get_str(body, toks, n, now, "windScale", d->wind_scale, sizeof(d->wind_scale));
    js_get_double(body, toks, n, now, "precip", &d->precip);
    return 0;
}

int wx_parse_24h(const char *body, wx_data_t *d, char *code_out, size_t code_n)
{
    jsmntok_t toks[WX_TOKENS];
    int n, root, arr, i, cnt;
    n = js_parse(body, toks, WX_TOKENS, &root);
    if (n < 0) return -1;
    js_code(body, toks, n, code_out, code_n);
    if (strcmp(code_out, "200") != 0) return -2;
    arr = js_obj_get(body, toks, n, root, "hourly");
    if (arr < 0 || toks[arr].type != JSMN_ARRAY) return -1;
    cnt = toks[arr].size;
    if (cnt > 24) cnt = 24;
    {
        int el = arr + 1;
        for (i = 0; i < cnt; i++) {
            char fx[32];
            int t = 0;
            double pr = 0.0;
            js_get_int(body, toks, n, el, "temp", &t);
            js_get_double(body, toks, n, el, "precip", &pr);
            d->hourly_temp[i] = t;
            d->hourly_precip[i] = pr;
            if (js_get_str(body, toks, n, el, "fxTime", fx, sizeof(fx)) == 0 && strlen(fx) >= 16)
                snprintf(d->hourly_fx[i], sizeof(d->hourly_fx[i]), "%.5s", fx + 11);
            else
                snprintf(d->hourly_fx[i], sizeof(d->hourly_fx[i]), "--:--");
            el = js_skip(toks, n, el);
        }
        /* short array (should not happen): pad with the last value */
        for (; i < 24; i++) {
            d->hourly_temp[i] = cnt > 0 ? d->hourly_temp[cnt - 1] : 0;
            d->hourly_precip[i] = 0.0;
            snprintf(d->hourly_fx[i], sizeof(d->hourly_fx[i]), "--:--");
        }
    }
    return 0;
}

int wx_parse_7d(const char *body, wx_data_t *d, char *code_out, size_t code_n)
{
    jsmntok_t toks[WX_TOKENS];
    int n, root, arr, i, cnt;
    n = js_parse(body, toks, WX_TOKENS, &root);
    if (n < 0) return -1;
    js_code(body, toks, n, code_out, code_n);
    if (strcmp(code_out, "200") != 0) return -2;
    arr = js_obj_get(body, toks, n, root, "daily");
    if (arr < 0 || toks[arr].type != JSMN_ARRAY) return -1;
    cnt = toks[arr].size;
    if (cnt > 7) cnt = 7;
    {
        int el = arr + 1;
        for (i = 0; i < cnt; i++) {
            char fx[32];
            int mx = 0, mn = 0;
            double pr = 0.0;
            js_get_int(body, toks, n, el, "tempMax", &mx);
            js_get_int(body, toks, n, el, "tempMin", &mn);
            js_get_double(body, toks, n, el, "precip", &pr);
            d->daily_max[i] = mx;
            d->daily_min[i] = mn;
            d->daily_precip[i] = pr;
            if (js_get_str(body, toks, n, el, "fxDate", fx, sizeof(fx)) == 0 && strlen(fx) >= 10)
                snprintf(d->daily_date[i], sizeof(d->daily_date[i]), "%.5s", fx + 5);
            else
                snprintf(d->daily_date[i], sizeof(d->daily_date[i]), "--.--");
            el = js_skip(toks, n, el);
        }
        for (; i < 7; i++) {
            d->daily_max[i] = cnt > 0 ? d->daily_max[cnt - 1] : 0;
            d->daily_min[i] = cnt > 0 ? d->daily_min[cnt - 1] : 0;
            d->daily_precip[i] = 0.0;
            snprintf(d->daily_date[i], sizeof(d->daily_date[i]), "--.--");
        }
    }
    return 0;
}

/* ---------------- cache ---------------- */

void wx_cache_save(const wx_data_t *d)
{
    FILE *f;
    int i;
    char dir[512];
    if (!d || !d->valid) return;
    snprintf(dir, sizeof(dir), "%s", WX_CACHE_PATH);
    {
        char *slash = strrchr(dir, '/');
        if (slash) *slash = '\0';
        mkdir(dir, 0755);
    }
    f = fopen(WX_CACHE_PATH, "w");
    if (!f) return;
    fprintf(f, "{\"city\":\"%s\",\"cond\":\"%s\",\"temp\":%d,\"feels_like\":%d,"
               "\"humidity\":%d,\"wind_dir\":\"%s\",\"wind_scale\":\"%s\",\"precip\":%.1f,"
               "\"updated_at\":%ld,\"hourly_temp\":[",
            d->city, d->cond, d->temp, d->feels_like, d->humidity,
            d->wind_dir, d->wind_scale, d->precip, (long)d->updated_at);
    for (i = 0; i < 24; i++) fprintf(f, "%s%d", i ? "," : "", d->hourly_temp[i]);
    fprintf(f, "],\"hourly_precip\":[");
    for (i = 0; i < 24; i++) fprintf(f, "%s%.1f", i ? "," : "", d->hourly_precip[i]);
    fprintf(f, "],\"hourly_fx\":[");
    for (i = 0; i < 24; i++) fprintf(f, "%s\"%s\"", i ? "," : "", d->hourly_fx[i]);
    fprintf(f, "],\"daily_max\":[");
    for (i = 0; i < 7; i++) fprintf(f, "%s%d", i ? "," : "", d->daily_max[i]);
    fprintf(f, "],\"daily_min\":[");
    for (i = 0; i < 7; i++) fprintf(f, "%s%d", i ? "," : "", d->daily_min[i]);
    fprintf(f, "],\"daily_precip\":[");
    for (i = 0; i < 7; i++) fprintf(f, "%s%.1f", i ? "," : "", d->daily_precip[i]);
    fprintf(f, "],\"daily_date\":[");
    for (i = 0; i < 7; i++) fprintf(f, "%s\"%s\"", i ? "," : "", d->daily_date[i]);
    fprintf(f, "]}\n");
    fclose(f);
}

/* read a JSON number array of up to `max` ints / doubles starting at array token `arr` */
static int js_num_array_i(const char *js, const jsmntok_t *toks, int n, int arr,
                          int *out, int max)
{
    int i, cnt;
    if (arr < 0 || toks[arr].type != JSMN_ARRAY) return -1;
    cnt = toks[arr].size;
    if (cnt > max) cnt = max;
    {
        int el = arr + 1;
        for (i = 0; i < cnt; i++) {
            char tmp[32];
            int len = toks[el].end - toks[el].start;
            if (len >= (int)sizeof(tmp)) len = (int)sizeof(tmp) - 1;
            memcpy(tmp, js + toks[el].start, (size_t)len);
            tmp[len] = '\0';
            out[i] = atoi(tmp);
            el = js_skip(toks, n, el);
        }
    }
    return cnt;
}

static int js_num_array_d(const char *js, const jsmntok_t *toks, int n, int arr,
                          double *out, int max)
{
    int i, cnt;
    if (arr < 0 || toks[arr].type != JSMN_ARRAY) return -1;
    cnt = toks[arr].size;
    if (cnt > max) cnt = max;
    {
        int el = arr + 1;
        for (i = 0; i < cnt; i++) {
            char tmp[32];
            int len = toks[el].end - toks[el].start;
            if (len >= (int)sizeof(tmp)) len = (int)sizeof(tmp) - 1;
            memcpy(tmp, js + toks[el].start, (size_t)len);
            tmp[len] = '\0';
            out[i] = atof(tmp);
            el = js_skip(toks, n, el);
        }
    }
    return cnt;
}

static int js_str_array(const char *js, const jsmntok_t *toks, int n, int arr,
                        char (*out)[8], int max)
{
    int i, cnt;
    if (arr < 0 || toks[arr].type != JSMN_ARRAY) return -1;
    cnt = toks[arr].size;
    if (cnt > max) cnt = max;
    {
        int el = arr + 1;
        for (i = 0; i < cnt; i++) {
            int len = toks[el].end - toks[el].start;
            if (len > 7) len = 7;
            memcpy(out[i], js + toks[el].start, (size_t)len);
            out[i][len] = '\0';
            el = js_skip(toks, n, el);
        }
    }
    return cnt;
}

int wx_cache_load(wx_data_t *d)
{
    FILE *f;
    char *body = NULL;
    long sz = 0;
    jsmntok_t toks[WX_TOKENS];
    int n, root, v;
    long upd = 0;
    if (!d) return -1;
    f = fopen(WX_CACHE_PATH, "r");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 65536) { fclose(f); return -1; }
    body = (char *)malloc((size_t)sz + 1);
    if (!body) { fclose(f); return -1; }
    if (fread(body, 1, (size_t)sz, f) != (size_t)sz) { free(body); fclose(f); return -1; }
    fclose(f);
    body[sz] = '\0';
    n = js_parse(body, toks, WX_TOKENS, &root);
    if (n < 0) { free(body); return -1; }
    memset(d, 0, sizeof(*d));
    if (js_get_str(body, toks, n, root, "city", d->city, sizeof(d->city)) != 0 ||
        js_get_str(body, toks, n, root, "cond", d->cond, sizeof(d->cond)) != 0) {
        free(body);
        return -1;
    }
    js_get_int(body, toks, n, root, "temp", &d->temp);
    js_get_int(body, toks, n, root, "feels_like", &d->feels_like);
    js_get_int(body, toks, n, root, "humidity", &d->humidity);
    js_get_str(body, toks, n, root, "wind_dir", d->wind_dir, sizeof(d->wind_dir));
    js_get_str(body, toks, n, root, "wind_scale", d->wind_scale, sizeof(d->wind_scale));
    js_get_double(body, toks, n, root, "precip", &d->precip);
    v = js_obj_get(body, toks, n, root, "updated_at");
    if (v >= 0) {
        char tmp[32];
        int len = toks[v].end - toks[v].start;
        if (len >= (int)sizeof(tmp)) len = (int)sizeof(tmp) - 1;
        memcpy(tmp, body + toks[v].start, (size_t)len);
        tmp[len] = '\0';
        upd = atol(tmp);
    }
    d->updated_at = (time_t)upd;
    js_num_array_i(body, toks, n, js_obj_get(body, toks, n, root, "hourly_temp"), d->hourly_temp, 24);
    js_num_array_d(body, toks, n, js_obj_get(body, toks, n, root, "hourly_precip"), d->hourly_precip, 24);
    js_str_array(body, toks, n, js_obj_get(body, toks, n, root, "hourly_fx"), d->hourly_fx, 24);
    js_num_array_i(body, toks, n, js_obj_get(body, toks, n, root, "daily_max"), d->daily_max, 7);
    js_num_array_i(body, toks, n, js_obj_get(body, toks, n, root, "daily_min"), d->daily_min, 7);
    js_num_array_d(body, toks, n, js_obj_get(body, toks, n, root, "daily_precip"), d->daily_precip, 7);
    js_str_array(body, toks, n, js_obj_get(body, toks, n, root, "daily_date"), d->daily_date, 7);
    free(body);
    d->valid = 1;
    return 0;
}

/* ---------------- HTTP ---------------- */

typedef struct { char *buf; size_t len, cap; } wx_resp_t;

static size_t wx_write_cb(void *ptr, size_t size, size_t nmemb, void *ud)
{
    wx_resp_t *r = (wx_resp_t *)ud;
    size_t n = size * nmemb;
    if (r->len + n + 1 > r->cap) {
        size_t nc = r->cap ? r->cap * 2 : 4096;
        char *nb;
        while (nc < r->len + n + 1) nc *= 2;
        if (nc > WX_RESP_CAP) return 0;   /* absurd body: abort the transfer */
        nb = (char *)realloc(r->buf, nc);
        if (!nb) return 0;
        r->buf = nb; r->cap = nc;
    }
    memcpy(r->buf + r->len, ptr, n);
    r->len += n;
    r->buf[r->len] = '\0';
    return n;
}

/* v2.11.1: gunzip one response body. 0 = ok (*out is a fresh
 * NUL-terminated buffer, *out_len its length without the NUL);
 * -1 = not valid gzip/zlib data, or the output would exceed
 * WX_RESP_CAP (absurd/corrupt body). windowBits 47 = auto-detect
 * the gzip vs zlib wrapper, so a plain zlib stream works too. */
static int wx_gunzip(const char *in, size_t in_len, char **out, size_t *out_len)
{
    z_stream zs;
    unsigned char *buf = NULL;
    size_t cap = 8192, len = 0;
    int rc;
    if (!in || in_len < 2 || !out) return -1;
    memset(&zs, 0, sizeof(zs));
    if (inflateInit2(&zs, 47) != Z_OK) return -1;
    zs.next_in = (Bytef *)in;
    zs.avail_in = (uInt)in_len;   /* in_len <= WX_RESP_CAP (256 KB): fits uInt */
    buf = (unsigned char *)malloc(cap + 1);
    if (!buf) { inflateEnd(&zs); return -1; }
    for (;;) {
        size_t have;
        if (len == cap) {
            unsigned char *nb;
            if (cap >= WX_RESP_CAP) { free(buf); inflateEnd(&zs); return -1; }
            cap *= 2;
            if (cap > WX_RESP_CAP) cap = WX_RESP_CAP;
            nb = (unsigned char *)realloc(buf, cap + 1);
            if (!nb) { free(buf); inflateEnd(&zs); return -1; }
            buf = nb;
        }
        zs.next_out = buf + len;
        zs.avail_out = (uInt)(cap - len);
        rc = inflate(&zs, Z_NO_FLUSH);
        have = (cap - len) - zs.avail_out;
        len += have;
        if (rc == Z_STREAM_END) break;
        if (rc != Z_OK && rc != Z_BUF_ERROR) { free(buf); inflateEnd(&zs); return -1; }
        if (have == 0 && zs.avail_in == 0) { free(buf); inflateEnd(&zs); return -1; }
    }
    inflateEnd(&zs);
    buf[len] = '\0';
    *out = (char *)buf;
    if (out_len) *out_len = len;
    return 0;
}

/* GET one endpoint. 0 = HTTP 200 with a body in *out (caller frees);
 * -1 = transport / HTTP error, err explains. */
static int wx_http_get(const wx_cfg_t *cfg, const char *path, char **out,
                       char *err, size_t err_n)
{
    CURL *curl = NULL;
    wx_resp_t resp = {0};
    char url[1024];
    char *esc_key = NULL;
    long http_code = 0;
    CURLcode rc;
    int ret = -1;
    char base[WX_MAX_HOST + 16];
    size_t bl;

    if (strstr(cfg->api_host, "://")) snprintf(base, sizeof(base), "%s", cfg->api_host);
    else snprintf(base, sizeof(base), "https://%s", cfg->api_host);
    bl = strlen(base);
    while (bl > 0 && base[bl - 1] == '/') base[--bl] = '\0';

    curl = curl_easy_init();
    if (!curl) { snprintf(err, err_n, "curl 初始化失败"); return -1; }
    esc_key = curl_easy_escape(curl, cfg->api_key, 0);
    snprintf(url, sizeof(url), "%s%s?location=%s&key=%s",
             base, path, cfg->city_id, esc_key ? esc_key : cfg->api_key);
    if (esc_key) curl_free(esc_key);

    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, wx_write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &resp);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 30L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
    /* Board clock at 1970 breaks HTTPS cert checks: NTP first (v2.5),
     * never -k. CA file present -> use it explicitly (chat.c pattern). */
    {
        FILE *cf = fopen("/etc/ssl/certs/cacert.pem", "r");
        if (cf) { fclose(cf); curl_easy_setopt(curl, CURLOPT_CAINFO, "/etc/ssl/certs/cacert.pem"); }
    }
    rc = curl_easy_perform(curl);
    if (rc != CURLE_OK) {
        snprintf(err, err_n, "网络请求失败：%s（先确认 WiFi 已连、NTP 已对时）",
                 curl_easy_strerror(rc));
        goto out;
    }
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
    if (!resp.buf) { snprintf(err, err_n, "服务器无响应"); goto out; }
    if (http_code != 200) {
        /* surface error.message when the API gives one */
        jsmntok_t toks[64];
        int n, root, msg;
        char m[128] = "";
        n = js_parse(resp.buf, toks, 64, &root);
        if (n >= 0) {
            msg = js_obj_get(resp.buf, toks, n, root, "message");
            if (msg < 0) {
                int e2 = js_obj_get(resp.buf, toks, n, root, "error");
                if (e2 >= 0) msg = js_obj_get(resp.buf, toks, n, e2, "message");
            }
            if (msg >= 0 && toks[msg].type == JSMN_STRING) {
                int len = toks[msg].end - toks[msg].start;
                if (len >= (int)sizeof(m)) len = (int)sizeof(m) - 1;
                memcpy(m, resp.buf + toks[msg].start, (size_t)len);
                m[len] = '\0';
            }
        }
        if (m[0]) snprintf(err, err_n, "HTTP %ld：%s", http_code, m);
        else snprintf(err, err_n, "HTTP %ld", http_code);
        goto out;
    }
    /* v2.11.1: QWeather gzips unconditionally (see the file header).
     * Sniff the gzip magic -- the Content-Encoding header cannot be
     * trusted to decide, the edge gzips even when unasked -- and
     * inflate before the body ever reaches jsmn. Plaintext bodies
     * pass through untouched. */
    if (resp.len >= 2 && (unsigned char)resp.buf[0] == 0x1f &&
        (unsigned char)resp.buf[1] == 0x8b) {
        char *plain = NULL;
        size_t plain_len = 0;
        if (wx_gunzip(resp.buf, resp.len, &plain, &plain_len) != 0) {
            snprintf(err, err_n, "天气数据解压失败");
            goto out;
        }
        free(resp.buf);
        resp.buf = plain;
        resp.len = plain_len;
    }
    *out = resp.buf;
    resp.buf = NULL;
    ret = 0;

out:
    free(resp.buf);
    if (curl) curl_easy_cleanup(curl);
    return ret;
}

/* map a QWeather API code to a plain-language reason */
static void wx_code_err(const char *code, char *err, size_t err_n)
{
    if (strcmp(code, "402") == 0) snprintf(err, err_n, "配额已用完（code 402）");
    else if (strcmp(code, "401") == 0) snprintf(err, err_n, "Key 无效（code 401）");
    else if (strcmp(code, "400") == 0) snprintf(err, err_n, "请求错误（code 400）");
    else if (strcmp(code, "403") == 0) snprintf(err, err_n, "无权限（code 403）");
    else if (strcmp(code, "404") == 0) snprintf(err, err_n, "城市不存在（code 404）");
    else if (strcmp(code, "429") == 0) snprintf(err, err_n, "请求太频繁（code 429）");
    else snprintf(err, err_n, "和风天气 code %s", code);
}

/* ---------------- refresh machinery ---------------- */

typedef struct {
    wx_data_t data;
    char err[256];
    int ok;
} wx_result_t;

static void wx_result_cb(void *param)
{
    wx_result_t *r = (wx_result_t *)param;
    pthread_mutex_lock(&g_lock);
    g_wx_busy = 0;
    if (r->ok) {
        g_wx_data = r->data;
        g_wx_data.valid = 1;
        g_wx_last_err[0] = '\0';
    } else {
        snprintf(g_wx_last_err, sizeof(g_wx_last_err), "%s", r->err);
    }
    pthread_mutex_unlock(&g_lock);
    if (r->ok) wx_cache_save(&r->data);
    ui_weather_apply_result(r->ok);
    free(r);
}

static void *wx_worker(void *arg)
{
    wx_cfg_t cfg = *(wx_cfg_t *)arg;
    wx_result_t *r;
    char *body = NULL;
    char err[256] = "";
    char code[16] = "";
    int rc;
    free(arg);
    r = (wx_result_t *)calloc(1, sizeof(*r));
    if (!r) return NULL;
    pthread_mutex_lock(&g_lock);
    r->data = g_wx_data;   /* keep the old arrays on a partial failure */
    pthread_mutex_unlock(&g_lock);
    snprintf(r->data.city, sizeof(r->data.city), "%s", cfg.city);

    rc = wx_http_get(&cfg, "/v7/weather/now", &body, err, sizeof(err));
    if (rc != 0) goto fail;
    rc = wx_parse_now(body, &r->data, code, sizeof(code));
    free(body); body = NULL;
    if (rc == -2) { wx_code_err(code, err, sizeof(err)); goto fail; }
    if (rc != 0) { snprintf(err, sizeof(err), "实时天气解析失败"); goto fail; }

    rc = wx_http_get(&cfg, "/v7/weather/24h", &body, err, sizeof(err));
    if (rc != 0) goto fail;
    rc = wx_parse_24h(body, &r->data, code, sizeof(code));
    free(body); body = NULL;
    if (rc == -2) { wx_code_err(code, err, sizeof(err)); goto fail; }
    if (rc != 0) { snprintf(err, sizeof(err), "24小时预报解析失败"); goto fail; }

    rc = wx_http_get(&cfg, "/v7/weather/7d", &body, err, sizeof(err));
    if (rc != 0) goto fail;
    rc = wx_parse_7d(body, &r->data, code, sizeof(code));
    free(body); body = NULL;
    if (rc == -2) { wx_code_err(code, err, sizeof(err)); goto fail; }
    if (rc != 0) { snprintf(err, sizeof(err), "7日预报解析失败"); goto fail; }

    r->data.updated_at = time(NULL);
    r->data.valid = 1;   /* v2.11 fix: wx_cache_save() early-returns
                          * unless d->valid is set -- without this the
                          * cache was never written and the offline
                          * path had nothing to show (test caught it). */
    r->ok = 1;
    lv_async_call(wx_result_cb, r);
    return NULL;

fail:
    free(body);
    snprintf(r->err, sizeof(r->err), "%s", err);
    r->ok = 0;
    lv_async_call(wx_result_cb, r);
    return NULL;
}

void wx_refresh_async(void)
{
    wx_cfg_t *copy;
    pthread_attr_t attr;
    pthread_t worker;
    int online;

    wx_reload_config();   /* a key saved on the web page takes effect now */
    pthread_mutex_lock(&g_lock);
    online = g_wifi_ok;
    pthread_mutex_unlock(&g_lock);
    if (g_wx_busy) return;
    if (!online) {
        pthread_mutex_lock(&g_lock);
        snprintf(g_wx_last_err, sizeof(g_wx_last_err), "无网络");
        pthread_mutex_unlock(&g_lock);
        return;
    }
    if (!g_wx_cfg.api_key[0]) {
        /* no key: local refuse, curl never runs (v2.7 chat pattern) */
        return;
    }
    copy = (wx_cfg_t *)malloc(sizeof(wx_cfg_t));
    if (!copy) return;
    *copy = g_wx_cfg;
    pthread_mutex_lock(&g_lock);
    g_wx_busy = 1;
    g_wx_last_auto = time(NULL);
    pthread_mutex_unlock(&g_lock);
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&worker, &attr, wx_worker, copy) != 0) {
        free(copy);
        pthread_mutex_lock(&g_lock);
        g_wx_busy = 0;
        snprintf(g_wx_last_err, sizeof(g_wx_last_err), "创建线程失败");
        pthread_mutex_unlock(&g_lock);
    }
    pthread_attr_destroy(&attr);
}

int wx_refresh_busy(void)
{
    int b;
    pthread_mutex_lock(&g_lock);
    b = g_wx_busy;
    pthread_mutex_unlock(&g_lock);
    return b;
}

int wx_auto_due(void)
{
    int online;
    if (g_wx_cfg.auto_min <= 0) return 0;
    if (!g_wx_cfg.api_key[0]) return 0;
    if (wx_refresh_busy()) return 0;
    pthread_mutex_lock(&g_lock);
    online = g_wifi_ok;
    pthread_mutex_unlock(&g_lock);
    if (!online) return 0;
    return (time(NULL) - g_wx_last_auto) >= (long)g_wx_cfg.auto_min * 60;
}

int wx_auto_min(void)
{
    int m;
    pthread_mutex_lock(&g_lock);
    m = g_wx_cfg.auto_min;
    pthread_mutex_unlock(&g_lock);
    return m;
}

long wx_data_age(void)
{
    if (!g_wx_data.valid) return LONG_MAX;
    return (long)(time(NULL) - g_wx_data.updated_at);
}

int wx_has_data(void) { return g_wx_data.valid; }

const wx_data_t *wx_data(void) { return &g_wx_data; }

void wx_toast_suffix(char *buf, size_t n)
{
    char city[32], cond[32];
    int temp, valid;
    if (!buf || n == 0) return;
    pthread_mutex_lock(&g_lock);
    valid = g_wx_data.valid;
    snprintf(city, sizeof(city), "%s", g_wx_data.city);
    snprintf(cond, sizeof(cond), "%s", g_wx_data.cond);
    temp = g_wx_data.temp;
    pthread_mutex_unlock(&g_lock);
    if (valid) snprintf(buf, n, "%s %d°C %s", city, temp, cond);
    else buf[0] = '\0';
}

void wx_last_error(char *buf, size_t n)
{
    if (!buf || n == 0) return;
    pthread_mutex_lock(&g_lock);
    snprintf(buf, n, "%s", g_wx_last_err);
    pthread_mutex_unlock(&g_lock);
}

void wx_status_text(char *buf, size_t n)
{
    char err[256];
    int busy, valid, online, has_key, auto_min;
    struct tm tmv;
    time_t t;
    if (!buf || n == 0) return;
    wx_last_error(err, sizeof(err));
    busy = wx_refresh_busy();
    valid = wx_has_data();
    pthread_mutex_lock(&g_lock);
    online = g_wifi_ok;
    has_key = g_wx_cfg.api_key[0] != '\0';
    auto_min = g_wx_cfg.auto_min;
    pthread_mutex_unlock(&g_lock);
    if (busy) { snprintf(buf, n, "正在更新…"); return; }
    if (!has_key) {
        snprintf(buf, n, "未设天气 Key：先在网页填 Key 或写 /data/weather.conf");
        return;
    }
    if (valid) {
        t = wx_data()->updated_at;
        localtime_r(&t, &tmv);
        if (!online) {
            snprintf(buf, n, "离线，显示上次更新 %02d:%02d", tmv.tm_hour, tmv.tm_min);
        } else if (err[0]) {
            snprintf(buf, n, "更新于 %02d:%02d · 上次刷新失败：%s", tmv.tm_hour, tmv.tm_min, err);
        } else if (auto_min > 0) {
            snprintf(buf, n, "更新于 %02d:%02d · 每%d分钟自动更新", tmv.tm_hour, tmv.tm_min, auto_min);
        } else {
            snprintf(buf, n, "更新于 %02d:%02d", tmv.tm_hour, tmv.tm_min);
        }
        return;
    }
    if (err[0]) { snprintf(buf, n, "更新失败：%s", err); return; }
    if (!online) snprintf(buf, n, "无网络，暂无天气数据");
    else snprintf(buf, n, "暂无数据，点刷新获取");
}

void wx_init(void)
{
    if (g_wx_inited) return;
    g_wx_inited = 1;
    wx_default_config(&g_wx_cfg);
    wx_load_config(&g_wx_cfg);
    g_wx_last_auto = time(NULL);
    {
        wx_data_t cached;
        if (wx_cache_load(&cached) == 0) {
            pthread_mutex_lock(&g_lock);
            g_wx_data = cached;
            pthread_mutex_unlock(&g_lock);
        }
    }
}
