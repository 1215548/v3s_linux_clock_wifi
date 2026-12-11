/* ui_clock.c -- v2.1: time settings.
 * The year/month/day rollers are REPLACED by an lv_calendar widget
 * (LVGL 8.3: tap a day to select, built-in prev/next month navigation
 * via the arrow header, initial month = current month). The hour /
 * minute rollers stay (0-23, 24-hour format). Pressing 设置时间
 * applies the calendar-selected date + hour/minute via `date -s`
 * (24h) and refreshes the calendar + rollers to the new system time.
 * Board has no RTC -- the "断电不保存" note stays.
 * v2.2 (item 1): (a) explicit year -/+ buttons under the calendar --
 * the calendar header only pages months, so changing the year meant
 * tapping the arrow 12 times. The year label under the calendar shows
 * the SHOWED year (what the calendar displays); it follows arrow
 * paging too, via a VALUE_CHANGED callback on the header (the header
 * is notified by lv_calendar_set_showed_date on every change).
 * (b) clock_refresh_from_system() re-reads the live system time into
 * the calendar + rollers; ui_poll_cb calls it when the screen is
 * entered and when an NTP sync completes while it is shown -- never
 * while the user is mid-selection. */
#include "common.h"
#include "screenshot.h"
#include "net.h"   /* v2.5: ntp_try_once_async (manual button shares the guarded start) */
#include "net.h"

lv_obj_t *g_clock_cal = NULL;   /* the calendar widget (test reads it back) */
lv_obj_t *g_clock_year_label = NULL;   /* v2.2: showed-year label under the calendar */
static lv_calendar_date_t g_sel_date;   /* calendar-selected date, init = today */

/* v2.2: year range for the -/+ buttons (the old year roller's range). */
#define CLOCK_YEAR_MIN 2024
#define CLOCK_YEAR_MAX 2035

static int clock_days_in_month(int y, int mo)
{
    static const int dm[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (mo == 2) {
        int leap = (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
        return leap ? 29 : 28;
    }
    return dm[mo - 1];
}

/* v2.2: show the calendar's SHOWED year in the label under it. Only
 * writes when the text changed (the header callback fires on every
 * set_showed_date, including programmatic ones). */
static void clock_update_year_label(void)
{
    if (!g_clock_cal || !g_clock_year_label) return;
    const lv_calendar_date_t *d = lv_calendar_get_showed_date(g_clock_cal);
    static int last_year = -1;
    if ((int)d->year == last_year) return;
    last_year = (int)d->year;
    lv_label_set_text_fmt(g_clock_year_label, "%d年", (int)d->year);
}

/* v2.2: step the SELECTED date's year, keeping month/day (the day is
 * clamped to the new year's month length: Feb 29 -> Feb 28 on a
 * non-leap year). The calendar follows to the same year+month, so the
 * label follows via cal_header_cb. Clamped to CLOCK_YEAR_MIN..MAX;
 * a step that would leave the range is a no-op. */
static void clock_step_year(int dir)
{
    if (!g_clock_cal) return;
    int y = (int)g_sel_date.year + dir;
    if (y < CLOCK_YEAR_MIN) y = CLOCK_YEAR_MIN;
    if (y > CLOCK_YEAR_MAX) y = CLOCK_YEAR_MAX;
    if (y == (int)g_sel_date.year) return;
    int day = (int)g_sel_date.day;
    int maxd = clock_days_in_month(y, (int)g_sel_date.month);
    if (day > maxd) day = maxd;
    g_sel_date.year = (uint32_t)y;
    g_sel_date.day = (uint32_t)day;
    lv_calendar_set_showed_date(g_clock_cal, (uint32_t)y, g_sel_date.month);
}

static void year_minus_cb(lv_event_t *e) { (void)e; clock_step_year(-1); }
static void year_plus_cb(lv_event_t *e) { (void)e; clock_step_year(+1); }

/* v2.2 (item 1b): refresh the calendar's showed/selected date, the
 * rollers and the year label from the LIVE system time. Called when
 * the time-setting screen is entered and when an NTP sync completes
 * while it is shown -- never continuously, so it cannot clobber a
 * selection the user is making. */
void clock_refresh_from_system(void)
{
    if (!g_clock_cal) return;
    time_t t = time(NULL); struct tm tmv; localtime_r(&t, &tmv);
    lv_calendar_set_today_date(g_clock_cal, (uint32_t)tmv.tm_year + 1900,
                               (uint32_t)tmv.tm_mon + 1, (uint32_t)tmv.tm_mday);
    lv_calendar_set_showed_date(g_clock_cal, (uint32_t)tmv.tm_year + 1900,
                                (uint32_t)tmv.tm_mon + 1);
    g_sel_date.year = (uint32_t)tmv.tm_year + 1900;
    g_sel_date.month = (uint32_t)tmv.tm_mon + 1;
    g_sel_date.day = (uint32_t)tmv.tm_mday;
    lv_roller_set_selected(g_roll_h, (uint16_t)tmv.tm_hour, LV_ANIM_OFF);
    lv_roller_set_selected(g_roll_mi, (uint16_t)tmv.tm_min, LV_ANIM_OFF);
    clock_update_year_label();
}

/* Build the exact `date -s` command for a given date + time. Pure
 * function, so the host test can verify the apply path without running
 * `date -s` (which would change the host clock). */
void clock_build_date_cmd(char *out, size_t n, int y, int mo, int d, int h, int mi)
{
    snprintf(out, n, "date -s \"%04d-%02d-%02d %02d:%02d:00\" 2>&1", y, mo, d, h, mi);
}

/* Selected date, for the host test (after a real calendar tap). */
void clock_selected_ymd(int *y, int *mo, int *d)
{
    if (y) *y = (int)g_sel_date.year;
    if (mo) *mo = (int)g_sel_date.month;
    if (d) *d = (int)g_sel_date.day;
}

void ntp_btn_cb(lv_event_t *e)
{
    (void)e;
    /* v2.5: same guarded one-shot start as the auto-sync on connect --
     * a second tap while a sync runs is a no-op (no double spawn).
     * The label still says syncing: one IS running. */
    ntp_try_once_async();
    /* v2.15: a manual sync defers the next automatic one (same
     * semantics as the weather auto-refresh: a manual refresh pushes
     * the next automatic one out). */
    pthread_mutex_lock(&g_lock);
    g_ntp_last = time(NULL);
    pthread_mutex_unlock(&g_lock);
    lv_label_set_text(g_ntp_label, "正在同步 NTP ...");
}

/* v2.15: NTP auto-sync interval options (minutes), 0 = off. */
static const int ntp_mins[] = {0, 15, 30, 60, 120};

static void ntp_dropdown_font(lv_obj_t *dd)
{
    lv_obj_set_style_text_font(dd, FONT_CJK, 0);
    lv_obj_t *list = lv_dropdown_get_list(dd);
    if (list) lv_obj_set_style_text_font(list, FONT_CJK, 0);
}

/* v2.15: NTP auto-sync interval dropdown. Mirrors wp_auto_dd_cb: the
 * value is saved at once and the timer is reset, so the next
 * automatic sync is one full interval away. Non-static: the host test
 * drives it directly. */
void ntp_auto_dd_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_VALUE_CHANGED) return;
    lv_obj_t *dd = lv_event_get_target(e);
    int idx = lv_dropdown_get_selected(dd);
    if (idx < 0 || idx > 4) idx = 0;
    g_ntp_auto_min = ntp_mins[idx];
    pthread_mutex_lock(&g_lock);
    g_ntp_last = time(NULL);
    pthread_mutex_unlock(&g_lock);
    ntp_config_save();
    char b[128];
    if (g_ntp_auto_min == 0) snprintf(b, sizeof(b), "NTP 自动更新：已关闭");
    else snprintf(b, sizeof(b), "NTP 自动更新：每 %d 分钟同步一次", g_ntp_auto_min);
    lv_label_set_text(g_ntp_label, b);
}

static void cal_value_cb(lv_event_t *e)
{
    /* NOTE (v2.1 bug found by the host test): the VALUE_CHANGED event is
     * sent by the calendar's child btnmatrix and BUBBLES to the calendar,
     * so lv_event_get_target() is the btnmatrix, NOT the calendar --
     * passing it to lv_calendar_get_pressed_date() reads garbage
     * (the btnmatrix struct reinterpreted as lv_calendar_t) and
     * crashes inside lv_btnmatrix_get_btn_text. The callback is
     * registered on the calendar, so the calendar is the CURRENT target. */
    lv_obj_t *cal = lv_event_get_current_target(e);
    lv_calendar_date_t d;
    if (lv_calendar_get_pressed_date(cal, &d) == LV_RES_OK) {
        g_sel_date = d;
    }
}

/* v2.2: the arrow header is notified (VALUE_CHANGED) by
 * lv_calendar_set_showed_date on every showed-date change -- arrow
 * paging included -- so the year label follows the calendar even
 * when the user pages months instead of using 年 -/+. */
static void cal_header_cb(lv_event_t *e)
{
    (void)e;
    clock_update_year_label();
}

void set_time_btn_cb(lv_event_t *e)
{
    (void)e;
    char hb[8], mib[8];
    lv_roller_get_selected_str(g_roll_h, hb, sizeof(hb));
    lv_roller_get_selected_str(g_roll_mi, mib, sizeof(mib));
    char cmd[160];
    clock_build_date_cmd(cmd, sizeof(cmd), (int)g_sel_date.year, (int)g_sel_date.month,
                         (int)g_sel_date.day, atoi(hb), atoi(mib));
    int r = run_cmd(cmd);
    if (r == 0) {
        /* v2.2: refresh the calendar + rollers to the NEW system time
         * (shared with the entry / NTP-sync refresh). */
        clock_refresh_from_system();
    }
    lv_label_set_text(g_ntp_label, r == 0 ? "时间已设置（系统时间，无 RTC，断电不保存）" : "设置时间失败（date 命令出错）");
}
void roller_opts(lv_obj_t *r, int from, int to, int cur)
{
    char opts[512] = ""; char tmp[16];
    for (int i = from; i <= to; i++) { snprintf(tmp, sizeof(tmp), "%02d\n", i); strncat(opts, tmp, sizeof(opts) - strlen(opts) - 1); }
    size_t l = strlen(opts); if (l) opts[l-1] = 0;
    lv_roller_set_options(r, opts, LV_ROLLER_MODE_NORMAL);
    lv_roller_set_visible_row_count(r, 3);
    lv_roller_set_selected(r, cur - from, LV_ANIM_OFF);
}
void build_clock(void)
{
    ntp_config_load();   /* v2.15: restore the NTP interval before the dropdown is built */
    scr_clock = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr_clock, lv_color_hex(0x101418), 0);
    mk_topbar(scr_clock, "时间设置");
    mk_label(scr_clock, "手动设置时间（无 RTC，断电不保存）", FONT_CJK, 0xffffff, LV_ALIGN_TOP_LEFT, 20, 66);
    time_t t = time(NULL); struct tm tmv; localtime_r(&t, &tmv);
    /* calendar (left) + hour/minute rollers (right). The calendar
     * starts on the current month with today highlighted. */
    g_sel_date.year = (uint32_t)tmv.tm_year + 1900;
    g_sel_date.month = (uint32_t)tmv.tm_mon + 1;
    g_sel_date.day = (uint32_t)tmv.tm_mday;
    g_clock_cal = lv_calendar_create(scr_clock);
    lv_obj_set_size(g_clock_cal, 360, 250);
    lv_obj_align(g_clock_cal, LV_ALIGN_TOP_LEFT, 40, 110);
    lv_obj_set_style_text_font(g_clock_cal, FONT_CJK, 0);
    lv_calendar_set_today_date(g_clock_cal, g_sel_date.year, g_sel_date.month, g_sel_date.day);
    lv_calendar_set_showed_date(g_clock_cal, g_sel_date.year, g_sel_date.month);
    lv_obj_t *cal_hdr = lv_calendar_header_arrow_create(g_clock_cal);
    lv_obj_add_event_cb(cal_hdr, cal_header_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(g_clock_cal, cal_value_cb, LV_EVENT_VALUE_CHANGED, NULL);
    /* v2.2 (item 1a): year -/+ under the calendar + the showed-year
     * label between them (the label is centred on the 40px buttons).
     * The NTP label + hint move down 38/30px to make room. */
    mk_btn(scr_clock, "年 -", 40, 366, 96, 40, year_minus_cb, NULL);
    g_clock_year_label = mk_label(scr_clock, "", FONT_CJK, 0xffffff, LV_ALIGN_TOP_LEFT, 144, 376);
    mk_btn(scr_clock, "年 +", 252, 366, 96, 40, year_plus_cb, NULL);
    clock_update_year_label();
    g_roll_h = lv_roller_create(scr_clock); lv_obj_set_size(g_roll_h, 90, 130); lv_obj_align(g_roll_h, LV_ALIGN_TOP_LEFT, 440, 110);
    roller_opts(g_roll_h, 0, 23, tmv.tm_hour);
    g_roll_mi = lv_roller_create(scr_clock); lv_obj_set_size(g_roll_mi, 90, 130); lv_obj_align(g_roll_mi, LV_ALIGN_TOP_LEFT, 560, 110);
    roller_opts(g_roll_mi, 0, 59, tmv.tm_min);
    mk_label(scr_clock, "时", FONT_CJK, 0xffffff, LV_ALIGN_TOP_LEFT, 476, 248);
    mk_label(scr_clock, "分", FONT_CJK, 0xffffff, LV_ALIGN_TOP_LEFT, 596, 248);
    mk_btn(scr_clock, "设置时间", 680, 130, 100, 56, set_time_btn_cb, NULL);
    mk_btn(scr_clock, "强制 NTP 同步", 440, 280, 220, 56, ntp_btn_cb, NULL);
    /* v2.15: NTP auto-sync interval. The dropdown list opens upward
     * on its own when there is no room below (lv_dropdown_open flips
     * direction), so y=348 is safe; no EVENT_BUBBLE -- it is far
     * below the top swipe strip (the wallpaper dropdowns at y=64
     * needed it, this one does not). */
    mk_label(scr_clock, "NTP 更新间隔：", FONT_CJK, 0xffffff, LV_ALIGN_TOP_LEFT, 440, 360);
    g_ntp_auto_dd = lv_dropdown_create(scr_clock);
    lv_dropdown_set_options(g_ntp_auto_dd, "关闭\n15 分钟\n30 分钟\n1 小时\n2 小时");
    lv_obj_set_size(g_ntp_auto_dd, 180, 44);
    lv_obj_align(g_ntp_auto_dd, LV_ALIGN_TOP_LEFT, 560, 348);
    int nai = 0;
    for (int i = 0; i < 5; i++) if (ntp_mins[i] == g_ntp_auto_min) nai = i;
    lv_dropdown_set_selected(g_ntp_auto_dd, nai);
    ntp_dropdown_font(g_ntp_auto_dd);
    lv_obj_add_event_cb(g_ntp_auto_dd, ntp_auto_dd_cb, LV_EVENT_VALUE_CHANGED, NULL);
    g_ntp_label = mk_label(scr_clock, "", FONT_CJK, 0x00ff88, LV_ALIGN_TOP_LEFT, 40, 418);
    lv_label_set_long_mode(g_ntp_label, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(g_ntp_label, 720);
    mk_label(scr_clock, "NTP：先 ntp.aliyun.com，失败换 pool.ntp.org", FONT_CJK, 0xaaaaaa, LV_ALIGN_TOP_LEFT, 40, 450);
}
