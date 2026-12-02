/* Host test for v2.11 -- the weather screen + QWeather data layer.
 * Real LVGL 8.3 + libcurl against a local plain-HTTP mock QWeather
 * server (test/mock_qweather.py on 127.0.0.1:18766; the app is pointed
 * at it with WX_API_HOST=http://127.0.0.1:18766 and the dummy key
 * WX_API_KEY=testkey -- never the real key). Fake time via LD_PRELOAD
 * test/fake_time.so + FAKE_TIME_EPOCH (the 30-min auto timer and the
 * data age are driven by time()).
 *
 * Modes (argv[1]):
 *   nokey   -- no key anywhere (env stripped, fake /data empty):
 *              entering the screen shows 未设天气 Key, no refresh
 *              starts, no data, toast suffix empty.
 *   mock    -- full flow, g_wifi_ok=1:
 *              - tap the 天气 ring card opens the weather screen
 *              - entering refreshes once (exactly 3 GETs, one per
 *                endpoint, location=101230101); a second entry does
 *                not re-query while the data is fresh
 *              - temp label "28°C", cond 多云, detail line, charts:
 *                24h line = the mock's 24 temps, 7d lines = mock
 *                max/min, precip bars = mock precip x10
 *              - toast suffix is "福州 28°C 多云"; cache.json written
 *              - switching province to 广东省 rebuilds the city
 *                dropdown (广州 first, auto-selected), saves the
 *                config, and queries immediately (3 GETs, 101280101,
 *                temp becomes 31°C 晴)
 *              - switching city to 深圳 queries immediately (3 GETs,
 *                101280601, temp 30°C 阴)
 *              - the 刷新 button queries immediately (3 GETs)
 *              - auto: wx_auto_due() is 0 right after a refresh, 1
 *                after FAKE_TIME_EPOCH advances 30 min; entering then
 *                re-queries (ui_weather_on_enter staleness path)
 *              - fonts: ° resolves in FONT_MID (adv_w 166, box 9x9)
 *                and its pixels match test/deg_golden.txt through the
 *                real LVGL decoder; the fixed weather strings decode
 *                in FONT_CJK
 *   offline -- /data/weather/cache.json pre-seeded + g_wifi_ok=0:
 *              the screen shows the cached 25°C 多云 labelled 离线，
 *              no refresh starts, toast suffix shows the cached data.
 *   gzip    -- (v2.11.1) same full flow as mock, but run_asan.sh points
 *              the app at a mock server started with WX_MOCK_GZIP=1,
 *              so all three bodies arrive as real gzip (like the real
 *              QWeather edge): values must match the plaintext mock.
 *   corrupt -- (v2.11.1) the mock runs with WX_MOCK_CORRUPT=1: the now
 *              body is gzip magic + garbage. The refresh must fail
 *              cleanly (no data, status shows 天气数据解压失败), the
 *              worker must return, no crash.
 * Build: see test/run_asan.sh (host libcurl). Run from the tree root,
 * under unshare tmpfs /data (so no host /data/weather.conf can leak
 * in). The mock server is started by run_asan.sh; its request log is
 * read from $WX_MOCK_LOG.
 * Exit 0 = all checks pass. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include "common.h"
#include "weather.h"
#include "ui_weather.h"

static int failures = 0;
#define CHECK(cond, msg) do { \
    if (cond) printf("PASS: %s\n", msg); \
    else { printf("FAIL: %s\n", msg); failures++; } \
} while (0)

static lv_color_t buf1[800 * 100];
static void dummy_flush(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *color_p)
{
    (void)drv; (void)area; (void)color_p;
    lv_disp_flush_ready(drv);
}

/* fake pointer indev: the test stages one point + pressed/released */
static lv_point_t stage_pt = {0, 0};
static lv_indev_state_t stage_state = LV_INDEV_STATE_REL;
static void fake_read(lv_indev_drv_t *drv, lv_indev_data_t *data)
{
    (void)drv;
    data->point = stage_pt;
    data->state = stage_state;
}
static void pump(int n)
{
    for (int i = 0; i < n; i++) { lv_tick_inc(5); lv_timer_handler(); usleep(1000); }
}
static void press(int x, int y) { stage_pt.x = x; stage_pt.y = y; stage_state = LV_INDEV_STATE_PR; pump(8); }
static void release(void) { stage_state = LV_INDEV_STATE_REL; pump(8); }
static void tap(int x, int y) { press(x, y); release(); pump(10); }

/* --- widget finders: walk scr_wx children by position/type --- */
static lv_obj_t *find_at(lv_coord_t x, lv_coord_t y, int is_chart, int is_dd)
{
    for (uint32_t k = 0; k < lv_obj_get_child_cnt(scr_wx); k++) {
        lv_obj_t *c = lv_obj_get_child(scr_wx, k);
        lv_area_t ar; lv_obj_get_coords(c, &ar);
        if (ar.x1 != x || ar.y1 != y) continue;
        if (is_chart && lv_obj_check_type(c, &lv_chart_class)) return c;
        if (is_dd && lv_obj_check_type(c, &lv_dropdown_class)) return c;
        if (!is_chart && !is_dd && lv_obj_check_type(c, &lv_label_class)) return c;
    }
    return NULL;
}
static lv_obj_t *find_btn_by_label(const char *text)
{
    for (uint32_t k = 0; k < lv_obj_get_child_cnt(scr_wx); k++) {
        lv_obj_t *c = lv_obj_get_child(scr_wx, k);
        if (!lv_obj_check_type(c, &lv_btn_class)) continue;
        lv_obj_t *lb = lv_obj_get_child(c, 0);
        if (lb && strcmp(lv_label_get_text(lb), text) == 0) return c;
    }
    return NULL;
}
static const char *label_at(lv_coord_t x, lv_coord_t y)
{
    lv_obj_t *l = find_at(x, y, 0, 0);
    return l ? lv_label_get_text(l) : "(no label)";
}
static int chart_point(lv_obj_t *chart, int series_idx, int point_idx)
{
    lv_chart_series_t *s = lv_chart_get_series_next(chart, NULL);
    for (int i = 0; i < series_idx && s; i++)
        s = lv_chart_get_series_next(chart, s);
    if (!s || !s->y_points) return -9999;
    return s->y_points[point_idx];
}

/* --- mock request log: count GETs for one location id --- */
static int count_gets(const char *loc)
{
    const char *path = getenv("WX_MOCK_LOG");
    FILE *f;
    char line[512];
    int n = 0;
    char needle[64];
    if (!path) return -1;
    snprintf(needle, sizeof(needle), "location=%s", loc);
    f = fopen(path, "r");
    if (!f) return -1;
    while (fgets(line, sizeof(line), f))
        if (strstr(line, needle)) n++;
    fclose(f);
    return n;
}

/* wait up to ~10 s (pumping LVGL) for a refresh to finish */
static int wait_refresh_done(void)
{
    for (int i = 0; i < 500; i++) {
        pump(2);
        if (!wx_refresh_busy() && wx_has_data()) return 1;
        usleep(10000);
    }
    return 0;
}

/* HH:MM of the fake clock, for status/update-line expectations */
static void fake_hhmm(char *buf, size_t n)
{
    time_t t = time(NULL);
    struct tm tmv;
    localtime_r(&t, &tmv);
    snprintf(buf, n, "%02d:%02d", tmv.tm_hour, tmv.tm_min);
}

static const char *menu_names9[9] = {
    "网络设置", "壁纸设置", "系统说明", "Nes游戏", "设备详情", "时间设置", "AI 对话", "天气", "返回首页",
};
static void card_centre(int i, int *x, int *y)
{
    for (uint32_t k = 0; k < lv_obj_get_child_cnt(scr_menu); k++) {
        lv_obj_t *c = lv_obj_get_child(scr_menu, k);
        lv_area_t ar; lv_obj_get_coords(c, &ar);
        if (lv_area_get_width(&ar) != 100 || lv_area_get_height(&ar) != 52) continue;
        lv_obj_t *lb = lv_obj_get_child(c, 0);
        if (lb && strcmp(lv_label_get_text(lb), menu_names9[i]) == 0) {
            *x = (ar.x1 + ar.x2) / 2; *y = (ar.y1 + ar.y2) / 2;
            return;
        }
    }
    *x = -1; *y = -1;
}

/* decode one UTF-8 char, return codepoint, advance *p */
static uint32_t utf8_next(const char **p)
{
    const unsigned char *s = (const unsigned char *)*p;
    uint32_t cp;
    if (s[0] < 0x80) { cp = s[0]; *p += 1; }
    else if ((s[0] & 0xE0) == 0xC0) { cp = ((s[0] & 0x1F) << 6) | (s[1] & 0x3F); *p += 2; }
    else { cp = ((s[0] & 0x0F) << 12) | ((s[1] & 0x3F) << 6) | (s[2] & 0x3F); *p += 3; }
    return cp;
}

int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "mock";
    /* gzip runs the same full flow as mock (run_asan.sh points it at
     * a gzip-serving mock); the CHECK labels keep saying "mock:". */
    int is_mock = strcmp(mode, "mock") == 0 || strcmp(mode, "gzip") == 0;
    int is_offline = strcmp(mode, "offline") == 0;
    int is_corrupt = strcmp(mode, "corrupt") == 0;
    char hhmm[8], msg[256];

    lv_init();
    static lv_disp_draw_buf_t draw_buf;
    lv_disp_draw_buf_init(&draw_buf, buf1, NULL, 800 * 100);
    static lv_disp_drv_t disp_drv;
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = 800; disp_drv.ver_res = 480;
    disp_drv.flush_cb = dummy_flush; disp_drv.draw_buf = &draw_buf;
    lv_disp_drv_register(&disp_drv);
    static lv_indev_drv_t indev_drv;
    lv_indev_drv_init(&indev_drv);
    indev_drv.type = LV_INDEV_TYPE_POINTER;
    indev_drv.read_cb = fake_read;
    lv_indev_drv_register(&indev_drv);

    if (is_offline) {
        /* pre-seed the cache before the screen builds (wx_init loads
         * it); g_wifi_ok stays 0 the whole run. The cache content is
         * written by run_asan.sh before launching this mode. */
        g_wifi_ok = 0;
    } else {
        g_wifi_ok = 1;
    }

    /* same build order as main(): menu first, weather screen before
     * toast_init so the toast can attach to it */
    build_menu();
    ui_weather_build();
    toast_init();
    lv_scr_load(scr_menu);
    pump(10);

    /* --- menu dispatch: tapping the 天气 card opens the screen ---
     * (this runs FIRST: a screen's children only get their real
     * coordinates once the screen is active -- lv_obj_set_pos/size
     * are applied on the display refresh cycle -- so the layout
     * checks below must run after entering the screen) */
    {
        int cx, cy; card_centre(7, &cx, &cy);
        CHECK(cx >= 0, "天气 card found on the ring (item 7)");
        if (cx >= 0) tap(cx, cy);
        CHECK(lv_scr_act() == scr_wx, "tap on 天气 card opens the weather screen");
    }
    pump(10);   /* let the refresh cycle apply the screen's coordinates */

    /* --- layout: dropdowns, temp/cond labels, 3 charts, back btn --- */
    CHECK(find_at(60, 56, 0, 1) != NULL, "weather screen has a province dropdown at (60,56)");
    CHECK(find_at(270, 56, 0, 1) != NULL, "weather screen has a city dropdown at (270,56)");
    CHECK(find_btn_by_label("刷新") != NULL, "weather screen has a 刷新 button");
    CHECK(find_at(12, 170, 1, 0) != NULL, "weather screen has the 24h temp chart at (12,170)");
    CHECK(find_at(410, 170, 1, 0) != NULL, "weather screen has the 7d max/min chart at (410,170)");
    CHECK(find_at(12, 320, 1, 0) != NULL, "weather screen has the 24h precip bar chart at (12,320)");
    {
        lv_obj_t *back = find_btn_by_label("返回菜单");
        int ok = 0;
        if (back) {
            lv_area_t ar; lv_obj_get_coords(back, &ar);
            ok = (ar.x1 == 662 && ar.y1 == 434);
        }
        CHECK(ok, "weather screen back button is bottom-right (662,434)");
    }

    if (!is_mock && !is_offline && !is_corrupt) {
        /* --- nokey mode --- */
        ui_weather_on_enter();
        pump(20);
        CHECK(!wx_refresh_busy(), "nokey: no refresh starts without a key");
        CHECK(!wx_has_data(), "nokey: no weather data without a key");
        {
            char st[256];
            wx_status_text(st, sizeof(st));
            snprintf(msg, sizeof(msg), "nokey: status shows 未设天气 Key (got: '%s')", st);
            CHECK(strncmp(st, "未设天气 Key", strlen("未设天气 Key")) == 0, msg);
        }
        {
            char suf[128];
            wx_toast_suffix(suf, sizeof(suf));
            CHECK(suf[0] == '\0', "nokey: toast suffix is empty with no data");
        }
        printf(failures ? "WEATHER TEST (%s): %d FAILURES\n" : "WEATHER TEST (%s): all checks passed\n",
               mode, failures);
        return failures ? 1 : 0;
    }

    if (is_corrupt) {
        /* --- corrupt mode (v2.11.1): the mock serves gzip magic +
         * garbage for now. The refresh must fail cleanly: no data,
         * status shows 天气数据解压失败, the worker returns, no crash. */
        ui_weather_on_enter();
        {
            int settled = 0;
            for (int i = 0; i < 1000 && !settled; i++) {
                pump(2);
                if (!wx_refresh_busy()) settled = 1;
                usleep(10000);
            }
            CHECK(settled, "corrupt: refresh settles (worker returns) on corrupt gzip");
        }
        CHECK(!wx_has_data(), "corrupt: no weather data from corrupt gzip");
        {
            char st[256];
            wx_status_text(st, sizeof(st));
            snprintf(msg, sizeof(msg), "corrupt: status shows 天气数据解压失败 (got: '%s')", st);
            CHECK(strstr(st, "天气数据解压失败") != NULL, msg);
        }
        printf(failures ? "WEATHER TEST (%s): %d FAILURES\n" : "WEATHER TEST (%s): all checks passed\n",
               mode, failures);
        return failures ? 1 : 0;
    }

    if (is_offline) {
        /* --- offline mode: cache only --- */
        CHECK(wx_has_data(), "offline: cached data loads at init");
        ui_weather_show();
        ui_weather_on_enter();   /* must NOT refresh while offline */
        pump(20);
        CHECK(!wx_refresh_busy(), "offline: no refresh starts while offline");
        snprintf(msg, sizeof(msg), "offline: temp label shows cached 25°C (got: '%s')", label_at(12, 100));
        CHECK(strcmp(label_at(12, 100), "25°C") == 0, msg);
        snprintf(msg, sizeof(msg), "offline: cond label shows cached 多云 (got: '%s')", label_at(150, 108));
        CHECK(strcmp(label_at(150, 108), "多云") == 0, msg);
        {
            char st[256];
            wx_status_text(st, sizeof(st));
            snprintf(msg, sizeof(msg), "offline: status shows 离线 + last update (got: '%s')", st);
            CHECK(strncmp(st, "离线，显示上次更新", strlen("离线，显示上次更新")) == 0, msg);
        }
        {
            char suf[128];
            wx_toast_suffix(suf, sizeof(suf));
            snprintf(msg, sizeof(msg), "offline: toast suffix shows cached data (got: '%s')", suf);
            CHECK(strcmp(suf, "福州 25°C 多云") == 0, msg);
        }
        printf(failures ? "WEATHER TEST (%s): %d FAILURES\n" : "WEATHER TEST (%s): all checks passed\n",
               mode, failures);
        return failures ? 1 : 0;
    }

    /* --- mock mode from here --- */
    CHECK(count_gets("101230101") == 0, "mock: no requests before entering the screen");

    /* entering refreshes once (3 GETs: now + 24h + 7d) */
    ui_weather_on_enter();
    CHECK(wait_refresh_done(), "mock: refresh finishes after entering");
    CHECK(count_gets("101230101") == 3, "mock: entering triggers exactly 3 GETs (one per endpoint)");
    snprintf(msg, sizeof(msg), "mock: temp label shows 28°C (got: '%s')", label_at(12, 100));
    CHECK(strcmp(label_at(12, 100), "28°C") == 0, msg);
    snprintf(msg, sizeof(msg), "mock: cond label shows 多云 (got: '%s')", label_at(150, 108));
    CHECK(strcmp(label_at(150, 108), "多云") == 0, msg);
    {
        const char *det = label_at(300, 112);
        snprintf(msg, sizeof(msg), "mock: detail line shows 体感/风向/湿度 (got: '%s')", det);
        CHECK(strstr(det, "体感29°C") && strstr(det, "南风2级") && strstr(det, "湿度52%"), msg);
    }
    fake_hhmm(hhmm, sizeof(hhmm));
    {
        const char *upd = label_at(620, 112);
        snprintf(msg, sizeof(msg), "mock: update label shows 更新 %s (got: '%s')", hhmm, upd);
        CHECK(strstr(upd, hhmm) != NULL, msg);
    }
    {
        char st[256];
        wx_status_text(st, sizeof(st));
        snprintf(msg, sizeof(msg), "mock: status shows 更新于 + 每30分钟自动更新 (got: '%s')", st);
        CHECK(strstr(st, "更新于") && strstr(st, "每30分钟自动更新"), msg);
    }
    {
        char suf[128];
        wx_toast_suffix(suf, sizeof(suf));
        snprintf(msg, sizeof(msg), "mock: toast suffix is '福州 28°C 多云' (got: '%s')", suf);
        CHECK(strcmp(suf, "福州 28°C 多云") == 0, msg);
    }

    /* a second entry while fresh does NOT re-query */
    ui_weather_on_enter();
    pump(20);
    CHECK(count_gets("101230101") == 3, "mock: second entry while fresh does not re-query");
    CHECK(!wx_auto_due(), "mock: auto refresh not due right after a refresh");

    /* charts map the mock data */
    {
        lv_obj_t *c24 = find_at(12, 170, 1, 0);
        lv_obj_t *c7d = find_at(410, 170, 1, 0);
        lv_obj_t *cpr = find_at(12, 320, 1, 0);
        CHECK(c24 && lv_chart_get_point_count(c24) == 24, "mock: 24h chart has 24 points");
        CHECK(c24 && chart_point(c24, 0, 0) == 26, "mock: 24h chart point 0 is 26 (mock hourly[0])");
        CHECK(c24 && chart_point(c24, 0, 9) == 28, "mock: 24h chart point 9 is 28 (mock hourly[9])");
        CHECK(c24 && chart_point(c24, 0, 23) == 24, "mock: 24h chart point 23 is 24 (mock hourly[23])");
        CHECK(c7d && lv_chart_get_point_count(c7d) == 7, "mock: 7d chart has 7 points");
        /* lv_chart_add_series inserts at the HEAD of the series list,
         * so get_series_next(NULL) returns the LAST added series: the
         * min series is index 0, the max series index 1 (the app holds
         * the series pointers directly, so it is unaffected). */
        CHECK(c7d && chart_point(c7d, 1, 0) == 28, "mock: 7d max series point 0 is 28");
        CHECK(c7d && chart_point(c7d, 1, 2) == 30, "mock: 7d max series point 2 is 30");
        CHECK(c7d && chart_point(c7d, 0, 0) == 18, "mock: 7d min series point 0 is 18");
        CHECK(c7d && chart_point(c7d, 0, 2) == 20, "mock: 7d min series point 2 is 20");
        CHECK(cpr && lv_chart_get_point_count(cpr) == 24, "mock: precip chart has 24 bars");
        CHECK(cpr && chart_point(cpr, 0, 0) == 0, "mock: precip bar 0 is 0 (0.0mm)");
        CHECK(cpr && chart_point(cpr, 0, 5) == 5, "mock: precip bar 5 is 5 (0.5mm x10)");
        CHECK(cpr && chart_point(cpr, 0, 13) == 12, "mock: precip bar 13 is 12 (1.2mm x10)");
    }

    /* cache written after the success */
    {
        FILE *f = fopen("/data/weather/cache.json", "r");
        int ok = 0;
        if (f) {
            char buf[4096];
            size_t n = fread(buf, 1, sizeof(buf) - 1, f);
            buf[n] = '\0';
            fclose(f);
            ok = strstr(buf, "\"temp\":28") && strstr(buf, "福州");
            if (!ok) printf("  cache.json content: %.200s\n", buf);
        } else {
            printf("  cache.json: cannot open (wx_cache_save did not write it)\n");
        }
        CHECK(ok, "mock: cache.json written with the Fuzhou data");
    }

    /* --- province switch: 广东省 -> city list rebuilds, capital
     * auto-selected, config saved, query fires immediately --- */
    {
        lv_obj_t *prov_dd = find_at(60, 56, 0, 1);
        lv_obj_t *city_dd = find_at(270, 56, 0, 1);
        int gd = wx_find_province("广东省");
        CHECK(gd >= 0, "mock: 广东省 exists in the province table");
        CHECK(prov_dd && city_dd, "mock: dropdowns found for the province switch");
        if (prov_dd && city_dd && gd >= 0) {
            lv_dropdown_set_selected(prov_dd, (uint16_t)gd);
            lv_event_send(prov_dd, LV_EVENT_VALUE_CHANGED, NULL);
            pump(5);
            const char *opts = lv_dropdown_get_options(city_dd);
            snprintf(msg, sizeof(msg), "mock: city options rebuild for 广东省 (got: '%s')", opts ? opts : "(null)");
            CHECK(opts && strncmp(opts, "广州", strlen("广州")) == 0, msg);
            CHECK(lv_dropdown_get_selected(city_dd) == 0, "mock: capital 广州 auto-selected (index 0)");
            CHECK(wait_refresh_done(), "mock: refresh finishes after the province switch");
            CHECK(count_gets("101280101") == 3, "mock: province switch queries 广州 immediately (3 GETs)");
            snprintf(msg, sizeof(msg), "mock: temp label shows 31°C after switching to 广州 (got: '%s')", label_at(12, 100));
            CHECK(strcmp(label_at(12, 100), "31°C") == 0, msg);
            snprintf(msg, sizeof(msg), "mock: cond label shows 晴 after switching to 广州 (got: '%s')", label_at(150, 108));
            CHECK(strcmp(label_at(150, 108), "晴") == 0, msg);
            {
                char suf[128];
                wx_toast_suffix(suf, sizeof(suf));
                CHECK(strcmp(suf, "广州 31°C 晴") == 0, "mock: toast suffix follows the city switch (广州 31°C 晴)");
            }
            {
                FILE *f = fopen("/data/weather.conf", "r");
                int ok = 0;
                if (f) {
                    char buf[1024];
                    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
                    buf[n] = '\0';
                    fclose(f);
                    ok = strstr(buf, "province=广东省") && strstr(buf, "city=广州") &&
                         strstr(buf, "location_id=101280101");
                }
                CHECK(ok, "mock: config file saved province=广东省 city=广州 location_id=101280101");
            }
        }
    }

    /* --- city switch within the province: 深圳 --- */
    {
        lv_obj_t *city_dd = find_at(270, 56, 0, 1);
        int gd = wx_find_province("广东省");
        int sz = gd >= 0 ? wx_find_city(gd, "101280601") : -1;
        CHECK(sz >= 0, "mock: 深圳 exists in the 广东省 city list");
        if (city_dd && sz >= 0) {
            lv_dropdown_set_selected(city_dd, (uint16_t)sz);
            lv_event_send(city_dd, LV_EVENT_VALUE_CHANGED, NULL);
            pump(5);
            CHECK(wait_refresh_done(), "mock: refresh finishes after the city switch");
            CHECK(count_gets("101280601") == 3, "mock: city switch queries 深圳 immediately (3 GETs)");
            snprintf(msg, sizeof(msg), "mock: temp label shows 30°C after switching to 深圳 (got: '%s')", label_at(12, 100));
            CHECK(strcmp(label_at(12, 100), "30°C") == 0, msg);
            snprintf(msg, sizeof(msg), "mock: cond label shows 阴 after switching to 深圳 (got: '%s')", label_at(150, 108));
            CHECK(strcmp(label_at(150, 108), "阴") == 0, msg);
        }
    }

    /* --- manual refresh button --- */
    {
        lv_obj_t *btn = find_btn_by_label("刷新");
        int before = count_gets("101280601");
        lv_area_t ar;
        CHECK(btn != NULL, "mock: 刷新 button found");
        if (btn) {
            lv_obj_get_coords(btn, &ar);
            tap((ar.x1 + ar.x2) / 2, (ar.y1 + ar.y2) / 2);
            CHECK(wait_refresh_done(), "mock: refresh finishes after the manual button");
            snprintf(msg, sizeof(msg), "mock: manual refresh adds 3 GETs (before %d, now %d)",
                     before, count_gets("101280601"));
            CHECK(count_gets("101280601") == before + 3, msg);
        }
    }

    /* --- 30-min auto refresh: not due now, due after the fake clock
     * advances 30 minutes; entering then re-queries --- */
    {
        long epoch;
        char ebuf[32];
        CHECK(!wx_auto_due(), "mock: auto refresh not due right after the manual refresh");
        epoch = (long)time(NULL) + 30 * 60;
        snprintf(ebuf, sizeof(ebuf), "%ld", epoch);
        setenv("FAKE_TIME_EPOCH", ebuf, 1);
        CHECK(wx_auto_due(), "mock: auto refresh due after the fake clock advances 30 min");
        {
            int before = count_gets("101280601");
            ui_weather_on_enter();   /* staleness path: age >= auto_min */
            CHECK(wait_refresh_done(), "mock: auto refresh finishes after entering at +30 min");
            snprintf(msg, sizeof(msg), "mock: entering at +30 min re-queries (before %d, now %d)",
                     before, count_gets("101280601"));
            CHECK(count_gets("101280601") == before + 3, msg);
        }
        CHECK(!wx_auto_due(), "mock: auto refresh not due again right after it fires");
    }

    /* --- fonts: ° in FONT_MID + real-decoder pixels; fixed strings in FONT_CJK --- */
    {
        lv_font_glyph_dsc_t dsc;
        int has = lv_font_get_glyph_dsc(&lv_font_gb2312_28, &dsc, 0x00B0, 0);
        CHECK(has, "font: U+00B0 ° resolves in FONT_MID");
        CHECK(has && dsc.adv_w == 10, "font: ° adv_w == 10 (raw 166, (166+8)>>4)");
        CHECK(has && dsc.box_w == 9 && dsc.box_h == 9, "font: ° box is 9x9");
        CHECK(has && dsc.ofs_x == 1 && dsc.ofs_y == 0, "font: ° ofs is (1,0)");
        const uint8_t *bmp = lv_font_get_bitmap_fmt_txt(&lv_font_gb2312_28, 0x00B0);
        CHECK(bmp != NULL, "font: ° bitmap decodes (non-NULL)");
        if (bmp) {
            FILE *f = fopen("test/deg_golden.txt", "r");
            if (!f) {
                printf("  cannot open test/deg_golden.txt (run from tree root)\n");
                CHECK(0, "font: ° pixels match test/deg_golden.txt (real LVGL decoder)");
            } else {
                int match = 1, nonzero = 0;
                for (int y = 0; y < 9 && match; y++) {
                    for (int x = 0; x < 9; x++) {
                        int gold = 0;
                        if (fscanf(f, "%d", &gold) != 1) { match = 0; break; }
                        int idx = y * 9 + x;
                        int got = (bmp[idx >> 1] >> ((idx & 1) ? 0 : 4)) & 0xF;
                        if (got != gold) {
                            printf("  pixel mismatch at (%d,%d): got %d want %d\n", x, y, got, gold);
                            match = 0; break;
                        }
                        if (got) nonzero++;
                    }
                }
                fclose(f);
                if (match && nonzero == 0) match = 0;
                CHECK(match, "font: ° pixels match test/deg_golden.txt (real LVGL decoder)");
            }
        }
        /* fixed weather-screen strings must all decode in FONT_CJK */
        const char *strs[] = {"省份", "城市", "刷新", "24小时气温", "7日最高/最低",
                              "24小时降水量", "天气", "返回菜单", NULL};
        int ok = 1;
        for (int i = 0; strs[i]; i++) {
            const char *p = strs[i];
            while (*p) {
                uint32_t cp = utf8_next(&p);
                lv_font_glyph_dsc_t d2;
                if (!lv_font_get_glyph_dsc(&lv_font_gb2312_16, &d2, cp, 0) || d2.adv_w == 0) {
                    printf("  missing 16px glyph U+%04X in '%s'\n", cp, strs[i]);
                    ok = 0;
                }
            }
        }
        CHECK(ok, "font: fixed weather strings all decode in FONT_CJK (16px)");
    }

    /* --- back returns to the menu --- */
    {
        lv_obj_t *back = find_btn_by_label("返回菜单");
        if (back) {
            lv_area_t ar; lv_obj_get_coords(back, &ar);
            tap((ar.x1 + ar.x2) / 2, (ar.y1 + ar.y2) / 2);
        }
        CHECK(lv_scr_act() == scr_menu, "mock: back button returns to the menu");
    }

    printf(failures ? "WEATHER TEST (%s): %d FAILURES\n" : "WEATHER TEST (%s): all checks passed\n",
           mode, failures);
    return failures ? 1 : 0;
}
