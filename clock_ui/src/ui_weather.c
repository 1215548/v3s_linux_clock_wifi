/* ui_weather.c -- v2.11: 和风天气 screen (9th ring-menu item).
 *
 * Layout (800x480, fixed landscape -- v2.7 chat precedent; the
 * screen stays landscape when the home screen is portrait):
 *   row 1 (y=56):  省份 dropdown, 城市 dropdown, 刷新 button
 *   row 2 (y=100): big temp (FONT_MID) + condition + details + update time
 *   charts (y=170..290): 24h temp line | 7d max/min lines
 *   chart 3 (y=320..390): 24h precip bars
 *   status line (y=398): busy / no-key / updated / offline-cache / failed
 * Content ends at y=418; the back button is the standard bottom-right
 * mk_topbar one (662,434) -- this screen is NOT an exception to the
 * v2.4 rule.
 *
 * City switching (user requirement): changing the province rebuilds
 * the city dropdown, auto-selects the capital, saves the config and
 * queries immediately; changing the city saves location_id and
 * queries immediately. Both dropdowns carry EVENT_BUBBLE (v2.2) so a
 * toast swipe starting on them still reaches the screen handler.
 *
 * Charts: lv_chart LINE (24 points / 2 series x 7 points) and BAR
 * (24 points). Precip is stored x10 (tenths of mm) because lv_chart
 * takes integer points -- the bars show relative amounts only, no
 * axis labels (a scale legend is a follow-up, not this version).
 * Y ranges are recomputed from the data on every apply so the shape
 * stays meaningful.
 */
#include "common.h"
#include "weather.h"
#include "wx_cities.h"
#include "ui_weather.h"

static lv_obj_t *g_wx_prov_dd = NULL;
static lv_obj_t *g_wx_city_dd = NULL;
static lv_obj_t *g_wx_temp_lbl = NULL;    /* big temp, FONT_MID */
static lv_obj_t *g_wx_cond_lbl = NULL;    /* condition, FONT_MID */
static lv_obj_t *g_wx_detail_lbl = NULL;  /* 体感/风向/湿度 */
static lv_obj_t *g_wx_update_lbl = NULL;  /* 更新 HH:MM */
static lv_obj_t *g_wx_status_lbl = NULL;
static lv_obj_t *g_wx_chart24 = NULL;
static lv_obj_t *g_wx_chart7d = NULL;
static lv_obj_t *g_wx_chart_pr = NULL;
static lv_chart_series_t *g_wx_ser24 = NULL;
static lv_chart_series_t *g_wx_ser_max = NULL;
static lv_chart_series_t *g_wx_ser_min = NULL;
static lv_chart_series_t *g_wx_ser_pr = NULL;

/* dropdown font: button text + the pop-up list (ui_wp.c pattern) */
static void wx_dropdown_font(lv_obj_t *dd)
{
    lv_obj_set_style_text_font(dd, FONT_CJK, 0);
    lv_obj_t *list = lv_dropdown_get_list(dd);
    if (list) lv_obj_set_style_text_font(list, FONT_CJK, 0);
}

/* join the province names with '\n' for lv_dropdown_set_options */
static void wx_prov_options(char *out, size_t n)
{
    size_t len = 0;
    int i;
    out[0] = '\0';
    for (i = 0; i < wx_province_count(); i++) {
        const char *name = wx_province_name(i);
        size_t need = strlen(name) + (i ? 1 : 0);
        if (len + need + 1 > n) break;
        if (i) { out[len++] = '\n'; out[len] = '\0'; }
        strcpy(out + len, name);
        len += strlen(name);
    }
}

static void wx_city_options(char *out, size_t n, int prov_idx)
{
    size_t len = 0;
    int i, cnt = wx_province_city_count(prov_idx);
    out[0] = '\0';
    for (i = 0; i < cnt; i++) {
        const char *name = wx_province_city_name(prov_idx, i);
        size_t need = strlen(name) + (i ? 1 : 0);
        if (len + need + 1 > n) break;
        if (i) { out[len++] = '\n'; out[len] = '\0'; }
        strcpy(out + len, name);
        len += strlen(name);
    }
}

/* apply the current wx_data() to the current-conditions row + charts.
 * Called from ui_weather_apply_result() and from build (cache). */
static void wx_apply_data(void)
{
    const wx_data_t *d = wx_data();
    int i;
    if (!d->valid) return;

    if (g_wx_temp_lbl) {
        char tb[16];
        snprintf(tb, sizeof(tb), "%d°C", d->temp);
        lv_label_set_text(g_wx_temp_lbl, tb);
    }
    if (g_wx_cond_lbl) lv_label_set_text(g_wx_cond_lbl, d->cond);
    if (g_wx_detail_lbl) {
        char db[128];
        snprintf(db, sizeof(db), "体感%d°C %s%s级 湿度%d%%",
                 d->feels_like, d->wind_dir, d->wind_scale, d->humidity);
        lv_label_set_text(g_wx_detail_lbl, db);
    }
    if (g_wx_update_lbl) {
        struct tm tmv;
        char ub[32];
        time_t t = d->updated_at;
        localtime_r(&t, &tmv);
        snprintf(ub, sizeof(ub), "更新 %02d:%02d", tmv.tm_hour, tmv.tm_min);
        lv_label_set_text(g_wx_update_lbl, ub);
    }
    /* 24h temp line: range covers the data with 2 deg padding */
    if (g_wx_chart24 && g_wx_ser24) {
        int lo = d->hourly_temp[0], hi = d->hourly_temp[0];
        for (i = 1; i < 24; i++) {
            if (d->hourly_temp[i] < lo) lo = d->hourly_temp[i];
            if (d->hourly_temp[i] > hi) hi = d->hourly_temp[i];
        }
        if (hi <= lo) hi = lo + 1;
        lv_chart_set_range(g_wx_chart24, LV_CHART_AXIS_PRIMARY_Y, (lv_coord_t)(lo - 2), (lv_coord_t)(hi + 2));
        for (i = 0; i < 24; i++)
            lv_chart_set_value_by_id(g_wx_chart24, g_wx_ser24, (uint16_t)i, (lv_coord_t)d->hourly_temp[i]);
        lv_chart_refresh(g_wx_chart24);
    }
    /* 7d max/min lines: one range for both series */
    if (g_wx_chart7d && g_wx_ser_max && g_wx_ser_min) {
        int lo = d->daily_min[0], hi = d->daily_max[0];
        for (i = 0; i < 7; i++) {
            if (d->daily_min[i] < lo) lo = d->daily_min[i];
            if (d->daily_max[i] > hi) hi = d->daily_max[i];
        }
        if (hi <= lo) hi = lo + 1;
        lv_chart_set_range(g_wx_chart7d, LV_CHART_AXIS_PRIMARY_Y, (lv_coord_t)(lo - 2), (lv_coord_t)(hi + 2));
        for (i = 0; i < 7; i++) {
            lv_chart_set_value_by_id(g_wx_chart7d, g_wx_ser_max, (uint16_t)i, (lv_coord_t)d->daily_max[i]);
            lv_chart_set_value_by_id(g_wx_chart7d, g_wx_ser_min, (uint16_t)i, (lv_coord_t)d->daily_min[i]);
        }
        lv_chart_refresh(g_wx_chart7d);
    }
    /* 24h precip bars: stored x10 (tenths of mm) -- lv_chart points
     * are integers, so small values would vanish unscaled. */
    if (g_wx_chart_pr && g_wx_ser_pr) {
        int mx = 0;
        for (i = 0; i < 24; i++) {
            int v = (int)(d->hourly_precip[i] * 10.0 + 0.5);
            if (v > mx) mx = v;
            lv_chart_set_value_by_id(g_wx_chart_pr, g_wx_ser_pr, (uint16_t)i, (lv_coord_t)v);
        }
        if (mx < 10) mx = 10;
        lv_chart_set_range(g_wx_chart_pr, LV_CHART_AXIS_PRIMARY_Y, 0, (lv_coord_t)(mx + 5));
        lv_chart_refresh(g_wx_chart_pr);
    }
}

void ui_weather_apply_result(int ok)
{
    (void)ok;
    if (!scr_wx) return;
    if (wx_has_data()) wx_apply_data();
    /* the status line refreshes on the next poll tick (guarded) */
}

void ui_weather_poll_tick(void)
{
    static char last[256] = "";
    char st[256];
    if (!g_wx_status_lbl) return;
    wx_status_text(st, sizeof(st));
    if (strcmp(last, st) != 0) {
        snprintf(last, sizeof(last), "%s", st);
        lv_label_set_text(g_wx_status_lbl, st);
    }
}

void ui_weather_on_enter(void)
{
    int auto_min;
    long age;
    int online;
    wx_reload_config();   /* a key saved on the web page takes effect now */
    if (!wx_has_data()) {
        wx_refresh_async();
        return;
    }
    pthread_mutex_lock(&g_lock);
    online = g_wifi_ok;
    pthread_mutex_unlock(&g_lock);
    if (!online) return;   /* offline: keep showing the cache */
    age = wx_data_age();
    auto_min = wx_auto_min();
    if (auto_min > 0) {
        if (age >= (long)auto_min * 60) wx_refresh_async();
    } else if (age >= 3600) {
        /* auto refresh off: still refresh data older than an hour */
        wx_refresh_async();
    }
}

/* --- dropdown / button callbacks (current_target rule) ------------ */

static void wx_prov_dd_cb(lv_event_t *e)
{
    lv_obj_t *dd;
    int prov_idx;
    wx_cfg_t cfg;
    char opts[1024];
    if (lv_event_get_code(e) != LV_EVENT_VALUE_CHANGED) return;
    dd = lv_event_get_current_target(e);
    prov_idx = (int)lv_dropdown_get_selected(dd);
    if (prov_idx < 0 || prov_idx >= wx_province_count()) return;
    /* rebuild the city dropdown for the new province, auto-select
     * the capital (index 0), save, and query immediately. */
    wx_city_options(opts, sizeof(opts), prov_idx);
    lv_dropdown_set_options(g_wx_city_dd, opts);
    lv_dropdown_set_selected(g_wx_city_dd, 0);
    cfg = *wx_config();
    snprintf(cfg.province, sizeof(cfg.province), "%s", wx_province_name(prov_idx));
    snprintf(cfg.city, sizeof(cfg.city), "%s", wx_province_city_name(prov_idx, 0));
    snprintf(cfg.city_id, sizeof(cfg.city_id), "%s", wx_province_city_id(prov_idx, 0));
    wx_save_config(&cfg);
    wx_reload_config();
    wx_refresh_async();
}

static void wx_city_dd_cb(lv_event_t *e)
{
    lv_obj_t *dd;
    int prov_idx, city_idx;
    wx_cfg_t cfg;
    if (lv_event_get_code(e) != LV_EVENT_VALUE_CHANGED) return;
    dd = lv_event_get_current_target(e);
    city_idx = (int)lv_dropdown_get_selected(dd);
    prov_idx = wx_find_province(wx_config()->province);
    if (prov_idx < 0) prov_idx = (int)lv_dropdown_get_selected(g_wx_prov_dd);
    if (prov_idx < 0 || prov_idx >= wx_province_count()) return;
    if (city_idx < 0 || city_idx >= wx_province_city_count(prov_idx)) return;
    cfg = *wx_config();
    snprintf(cfg.city, sizeof(cfg.city), "%s", wx_province_city_name(prov_idx, city_idx));
    snprintf(cfg.city_id, sizeof(cfg.city_id), "%s", wx_province_city_id(prov_idx, city_idx));
    wx_save_config(&cfg);
    wx_reload_config();
    wx_refresh_async();
}

static void wx_refresh_btn_cb(lv_event_t *e)
{
    (void)e;
    wx_refresh_async();
}

static lv_obj_t *wx_mk_chart(lv_obj_t *par, int x, int y, int w, int h,
                             lv_chart_type_t type, uint16_t points)
{
    lv_obj_t *ch = lv_chart_create(par);
    lv_obj_set_size(ch, w, h);
    lv_obj_set_pos(ch, x, y);
    lv_chart_set_type(ch, type);
    lv_chart_set_point_count(ch, points);
    lv_chart_set_div_line_count(ch, 3, 4);
    lv_obj_set_style_bg_color(ch, lv_color_hex(0x141c26), 0);
    lv_obj_set_style_border_color(ch, lv_color_hex(0x1a2733), 0);
    lv_obj_set_style_border_width(ch, 1, 0);
    lv_obj_set_style_radius(ch, 8, 0);
    lv_obj_set_style_pad_all(ch, 0, 0);
    return ch;
}

void ui_weather_build(void)
{
    char opts[2048];
    char city_opts[1024];
    int prov_idx, city_idx;
    wx_cfg_t cfg;

    wx_init();
    cfg = *wx_config();
    prov_idx = wx_find_province(cfg.province);
    if (prov_idx < 0) prov_idx = wx_find_province(WX_DEFAULT_PROV);
    if (prov_idx < 0) prov_idx = 0;
    city_idx = wx_find_city(prov_idx, cfg.city_id);
    if (city_idx < 0) city_idx = 0;

    scr_wx = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr_wx, lv_color_hex(0x101418), 0);
    mk_topbar(scr_wx, "天气");   /* back button bottom-right (662,434) */

    /* row 1: province / city / refresh */
    mk_label(scr_wx, "省份", FONT_CJK, 0xaaaaaa, LV_ALIGN_TOP_LEFT, 12, 66);
    g_wx_prov_dd = lv_dropdown_create(scr_wx);
    wx_prov_options(opts, sizeof(opts));
    lv_dropdown_set_options(g_wx_prov_dd, opts);
    lv_dropdown_set_selected(g_wx_prov_dd, (uint16_t)prov_idx);
    lv_obj_set_size(g_wx_prov_dd, 150, 40);
    lv_obj_set_pos(g_wx_prov_dd, 60, 56);
    wx_dropdown_font(g_wx_prov_dd);
    lv_obj_add_flag(g_wx_prov_dd, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_add_event_cb(g_wx_prov_dd, wx_prov_dd_cb, LV_EVENT_VALUE_CHANGED, NULL);

    mk_label(scr_wx, "城市", FONT_CJK, 0xaaaaaa, LV_ALIGN_TOP_LEFT, 222, 66);
    g_wx_city_dd = lv_dropdown_create(scr_wx);
    wx_city_options(city_opts, sizeof(city_opts), prov_idx);
    lv_dropdown_set_options(g_wx_city_dd, city_opts);
    lv_dropdown_set_selected(g_wx_city_dd, (uint16_t)city_idx);
    lv_obj_set_size(g_wx_city_dd, 150, 40);
    lv_obj_set_pos(g_wx_city_dd, 270, 56);
    wx_dropdown_font(g_wx_city_dd);
    lv_obj_add_flag(g_wx_city_dd, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_add_event_cb(g_wx_city_dd, wx_city_dd_cb, LV_EVENT_VALUE_CHANGED, NULL);

    mk_btn(scr_wx, "刷新", 432, 56, 100, 40, wx_refresh_btn_cb, NULL);

    /* row 2: current conditions. The condition text is API data
     * (unbounded: 多云/小雨/雷阵雨/…) so it MUST use the full-coverage
     * 16px font -- the 28px font is a curated subset and would render
     * an unseen condition blank. Only the fixed temp digits + °C use
     * FONT_MID (the ° glyph is added in v2.11, see gen_weather_glyphs.py). */
    g_wx_temp_lbl = mk_label(scr_wx, "--°C", FONT_MID, 0x00d4ff, LV_ALIGN_TOP_LEFT, 12, 100);
    g_wx_cond_lbl = mk_label(scr_wx, "--", FONT_CJK, 0xffffff, LV_ALIGN_TOP_LEFT, 150, 108);
    g_wx_detail_lbl = mk_label(scr_wx, "", FONT_CJK, 0xaaaaaa, LV_ALIGN_TOP_LEFT, 300, 112);
    g_wx_update_lbl = mk_label(scr_wx, "", FONT_CJK, 0x888888, LV_ALIGN_TOP_LEFT, 620, 112);
    lv_obj_set_width(g_wx_update_lbl, 168);
    lv_obj_set_style_text_align(g_wx_update_lbl, LV_TEXT_ALIGN_RIGHT, 0);

    /* charts row: 24h temp | 7d max/min */
    mk_label(scr_wx, "24小时气温", FONT_CJK, 0xaaaaaa, LV_ALIGN_TOP_LEFT, 12, 150);
    mk_label(scr_wx, "7日最高/最低", FONT_CJK, 0xaaaaaa, LV_ALIGN_TOP_LEFT, 410, 150);
    g_wx_chart24 = wx_mk_chart(scr_wx, 12, 170, 378, 120, LV_CHART_TYPE_LINE, 24);
    g_wx_ser24 = lv_chart_add_series(g_wx_chart24, lv_color_hex(0x00d4ff), LV_CHART_AXIS_PRIMARY_Y);
    g_wx_chart7d = wx_mk_chart(scr_wx, 410, 170, 378, 120, LV_CHART_TYPE_LINE, 7);
    g_wx_ser_max = lv_chart_add_series(g_wx_chart7d, lv_color_hex(0xff6b6b), LV_CHART_AXIS_PRIMARY_Y);
    g_wx_ser_min = lv_chart_add_series(g_wx_chart7d, lv_color_hex(0x4da6ff), LV_CHART_AXIS_PRIMARY_Y);

    /* chart 3: 24h precip bars */
    mk_label(scr_wx, "24小时降水量", FONT_CJK, 0xaaaaaa, LV_ALIGN_TOP_LEFT, 12, 300);
    g_wx_chart_pr = wx_mk_chart(scr_wx, 12, 320, 776, 70, LV_CHART_TYPE_BAR, 24);
    g_wx_ser_pr = lv_chart_add_series(g_wx_chart_pr, lv_color_hex(0x4da6ff), LV_CHART_AXIS_PRIMARY_Y);

    /* status line (ends y=418) */
    g_wx_status_lbl = mk_label(scr_wx, "", FONT_CJK, 0x888888, LV_ALIGN_TOP_LEFT, 12, 398);
    lv_obj_set_width(g_wx_status_lbl, 776);

    /* show the cache immediately when there is one (offline first
     * paint); a live refresh follows on entry if it is stale. */
    if (wx_has_data()) wx_apply_data();
    ui_weather_poll_tick();
}

void ui_weather_show(void)
{
    if (scr_wx) show(scr_wx);
}
