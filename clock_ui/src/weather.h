/*
 * weather.h -- v2.11: QWeather (和风天气) data layer.
 *
 * Data comes from the account's dedicated host (default
 * pn5u9ygthx.re.qweatherapi.com) with key= auth, three GETs per
 * refresh: /v7/weather/now, /v7/weather/24h, /v7/weather/7d.
 * Transport is libcurl on the already-linked 8.3 static stack
 * (OpenSSL 3.4.0 + c-ares), worker pthread + lv_async_call back to
 * the LVGL thread -- the v2.7 chat pattern (chat.c / ui_chat.c).
 * JSON is parsed with vendored jsmn (src/jsmn.h, single header,
 * MIT); one TU (jsmn_impl.c) compiles the implementation, everyone
 * else defines JSMN_HEADER first.
 *
 * Key handling (v2.7/v2.8 lessons): the key NEVER enters the build.
 * It is read from /data/weather.conf (written by the web page's
 * POST /weatherkey, mirroring v2.6 /apikey, or by hand) and re-read
 * on every refresh, so a key saved on the web page takes effect
 * without restarting the app. Env WX_API_KEY / WX_API_HOST override
 * the file -- host-test use only (mock server); the board sets no
 * env vars. No key -> local refuse, curl never runs.
 *
 * Cache: after each successful refresh a slim summary is saved to
 * /data/weather/cache.json; on startup / offline it is read first
 * and shown labelled "离线，显示上次更新 HH:MM".
 */
#ifndef WX_WEATHER_H
#define WX_WEATHER_H

#include <stddef.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WX_CONF_PATH  "/data/weather.conf"
#define WX_CACHE_PATH "/data/weather/cache.json"
#define WX_DEFAULT_HOST "pn5u9ygthx.re.qweatherapi.com"
#define WX_DEFAULT_PROV "福建省"
#define WX_DEFAULT_CITY "福州"
#define WX_DEFAULT_CITY_ID "101230101"
#define WX_DEFAULT_AUTO_MIN 30
#define WX_MAX_KEY 256
#define WX_MAX_HOST 128

typedef struct {
    char api_host[WX_MAX_HOST];  /* dedicated host, no scheme (or full base incl. scheme for tests) */
    char api_key[WX_MAX_KEY];
    char province[32];
    char city[32];
    char city_id[16];
    int auto_min;                /* minutes between auto refreshes, 0 = off */
} wx_cfg_t;

typedef struct {
    char city[32];
    char cond[32];               /* 多云 */
    int temp;                    /* 28 */
    int feels_like;              /* 29 */
    int humidity;                /* 52 */
    char wind_dir[16];           /* 南风 */
    char wind_scale[8];          /* "2" or "1-3" (kept as a string) */
    double precip;               /* now precip, mm */
    int hourly_temp[24];
    double hourly_precip[24];
    char hourly_fx[24][8];       /* "16:00" */
    int daily_max[7];
    int daily_min[7];
    double daily_precip[7];
    char daily_date[7][8];       /* "12-02" */
    time_t updated_at;
    int valid;                   /* 1 = have data (live or cache) */
} wx_data_t;

/* defaults: dedicated host, 福建/福州, 30 min auto refresh */
void wx_default_config(wx_cfg_t *cfg);
/* read WX_CONF_PATH into cfg (defaults first, then file, then env).
 * Returns 0 if the file was read, -1 if missing (defaults + env still applied). */
int wx_load_config(wx_cfg_t *cfg);
/* atomic write (tmp + rename) of the whole config */
int wx_save_config(const wx_cfg_t *cfg);
/* current config (loaded at build, re-read on every refresh) */
const wx_cfg_t *wx_config(void);

/* city table (src/wx_cities.h): every Location ID verified live */
int wx_province_count(void);
const char *wx_province_name(int idx);
int wx_province_city_count(int prov_idx);
const char *wx_province_city_name(int prov_idx, int city_idx);
const char *wx_province_city_id(int prov_idx, int city_idx);
int wx_find_province(const char *prov);              /* -1 if unknown */
int wx_find_city(int prov_idx, const char *city_id); /* -1 if unknown */

/* init: load config + cache. Called once from ui_weather_build(). */
void wx_init(void);
/* re-read the config file (picks up a key saved on the web page). */
void wx_reload_config(void);

/* --- refresh machinery (worker thread + lv_async_call, chat pattern) --- */
/* Start one refresh (3 GETs). No-op while one is running, while
 * offline (g_wifi_ok == 0), or with no key set (local refuse, curl
 * never runs). Stamps the auto timer on launch. */
void wx_refresh_async(void);
int wx_refresh_busy(void);
/* auto refresh due? (auto_min > 0, online, key set, interval elapsed) */
int wx_auto_due(void);
/* configured auto-refresh interval (minutes, 0 = off), lock-safe read */
int wx_auto_min(void);
/* seconds since the current data was fetched (large if none) */
long wx_data_age(void);

int wx_has_data(void);
const wx_data_t *wx_data(void);   /* valid only if wx_has_data() */
/* "福州 28°C 多云" for the toast network line, "" when no data */
void wx_toast_suffix(char *buf, size_t n);
/* last failure reason ("" when none / after a success) */
void wx_last_error(char *buf, size_t n);
/* status line for the weather screen (busy / no-key / updated / offline-cache / failed) */
void wx_status_text(char *buf, size_t n);

/* cache: save after a success, load at init / offline */
void wx_cache_save(const wx_data_t *d);
int wx_cache_load(wx_data_t *d);

/* pure helpers, host-testable: parse one endpoint body into d.
 * Return 0 ok, -1 malformed, -2 API code != 200 (code_out gets it). */
int wx_parse_now(const char *body, wx_data_t *d, char *code_out, size_t code_n);
int wx_parse_24h(const char *body, wx_data_t *d, char *code_out, size_t code_n);
int wx_parse_7d(const char *body, wx_data_t *d, char *code_out, size_t code_n);

#ifdef __cplusplus
}
#endif
#endif /* WX_WEATHER_H */
