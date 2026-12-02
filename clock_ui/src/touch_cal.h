/* touch_cal.h -- v3s_clock_ui v1.4: runtime touch calibration.
 * The board's NS2009 raw range is much narrower than 0..4096, but
 * lv_drivers evdev only knows compile-time EVDEV_HOR/MIN/MAX (0..4096
 * in lv_drv_conf.h). This module loads the real range from
 * touch_cal.txt at startup and remaps in the LVGL read_cb wrapper
 * (see touch_cal.c). */
#ifndef TOUCH_CAL_H
#define TOUCH_CAL_H
#include "common.h"

/* Last mapped touch point, for the live readout on the menu screen
 * (updated by touch_read_cb, displayed by ui_poll_cb). */
extern volatile int g_touch_x, g_touch_y, g_touch_pressed;

/* Calibration state: 1 = a valid touch_cal.txt was loaded and is applied. */
extern int g_cal_loaded;
extern int g_cal_xmin, g_cal_xmax, g_cal_ymin, g_cal_ymax;
extern char g_cal_path[128];   /* path actually used, "" when none found */

void touch_cal_load(void);     /* startup: search, parse, validate, log */
void touch_read_cb(lv_indev_drv_t *drv, lv_indev_data_t *data);
/* v2.3: physical -> logical point map (same transform LVGL's
 * indev_pointer_proc applies; see touch_cal.c). Pure function for the
 * touch log line and host tests -- NEVER apply it to data->point
 * (LVGL rotates the point itself after read_cb returns). */
void touch_phys_to_logical(int px, int py, int *lx, int *ly);

#endif /* TOUCH_CAL_H */
