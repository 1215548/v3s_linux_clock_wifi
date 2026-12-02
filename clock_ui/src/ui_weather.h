/*
 * ui_weather.h -- v2.11: 和风天气 screen (9th ring-menu item).
 *
 * Fixed 800x480 landscape screen (v2.7 chat precedent; stays
 * landscape in portrait). Layout: province/city dropdowns + 刷新,
 * current conditions, 24h temp line, 7d max/min lines, 24h precip
 * bars, status line. Every widget sets FONT_CJK / FONT_MID
 * explicitly (v2.8 lesson: never rely on the LVGL default font).
 *
 * Event-callback rule (v2.7/v2.9): use lv_event_get_current_target(),
 * never lv_event_get_target() on bubbled events. Network runs on the
 * weather.c worker thread; results arrive via lv_async_call and land
 * here through ui_weather_apply_result().
 */
#ifndef WX_UI_WEATHER_H
#define WX_UI_WEATHER_H

#include "lvgl/lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* build the screen once (main(), before toast_init so the toast can
 * attach its gesture handler to it). Loads config + cache. */
void ui_weather_build(void);
/* switch to the weather screen (menu dispatch). */
void ui_weather_show(void);
/* entering the screen: refresh when there is no data, or when the
 * data is older than the auto interval (called from ui_poll_cb's
 * screen-entry detection). */
void ui_weather_on_enter(void);
/* per-tick on the weather screen: refresh the status line (cheap,
 * guarded writer). Called from ui_poll_cb. */
void ui_weather_poll_tick(void);
/* a refresh just finished (ok = 1 success): repaint current values
 * + all three charts from wx_data(). Called from weather.c's
 * lv_async_call result callback, on the LVGL thread. */
void ui_weather_apply_result(int ok);

#ifdef __cplusplus
}
#endif
#endif /* WX_UI_WEATHER_H */
