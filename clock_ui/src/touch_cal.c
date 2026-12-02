/* touch_cal.c -- v3s_clock_ui v1.4: runtime touch calibration.
 *
 * Root cause (board report 2026-11-30): v1.1/v1.3 never read
 * touch_cal.txt at all. lv_drivers/indev/evdev.c maps raw coordinates
 * with the COMPILE-TIME constants EVDEV_HOR_MIN/MAX / EVDEV_VER_MIN/MAX
 * (0..4096 in lv_drv_conf.h), so the real NS2009 range -- much narrower
 * than 0..4096, corner errors ~115px X / ~155px Y uncalibrated -- was
 * stretched over the whole screen and every button landed in the wrong
 * place ("进入菜单" tapped, nothing happened; top-down pull-down dead).
 *
 * Fix: load the range from touch_cal.txt at startup and remap in the
 * app's LVGL read_cb wrapper (touch_read_cb), which wraps evdev_read.
 * lv_drv_conf.h is intentionally left untouched: evdev_read still does
 * its fixed 0..4096 -> screen map first, the wrapper inverts that map
 * (raw ~= screen * 4096 / res) and then applies the runtime range.
 * The double integer map costs < ~1 screen pixel of precision
 * (screen quantisation +/-0.5px scaled by 4096/span, span is ~2000+),
 * far below the 76px button height. When no valid file is found the
 * wrapper passes evdev values through untouched (g_cal_loaded == 0),
 * so uncalibrated behaviour is byte-identical to v1.3.
 *
 * File format -- BOTH forms are accepted, so the file the earlier
 * input demo wrote can be copied verbatim:
 *   xmin=1234 xmax=3456 ymin=567 ymax=3456   (key=value form)
 *   1234 3456 567 3456                        (plain four ints, as
 *                                              written by lvgl_demo_input
 *                                              / lvgl_demo_calib)
 * Search order: ./touch_cal.txt, /usr/bin/touch_cal.txt,
 * /data/touch_cal.txt -- first one found wins. (When started from
 * /etc/init.d the cwd is / , so ./touch_cal.txt normally misses and
 * /usr/bin/touch_cal.txt -- next to the binary -- is the useful one.)
 *
 * Validation: xmin<xmax, ymin<ymax, each span >= 100, all values in
 * 0..4096. Anything else logs "cal: touch_cal.txt bad, using 0..4095"
 * and falls back to the full range.
 */
#include "touch_cal.h"
#include "lv_drivers/indev/evdev.h"
#include <stdarg.h>

volatile int g_touch_x = 0, g_touch_y = 0, g_touch_pressed = 0;
int g_cal_loaded = 0;
int g_cal_xmin = 0, g_cal_xmax = 4096, g_cal_ymin = 0, g_cal_ymax = 4096;
char g_cal_path[128] = "";

/* Log to stdout AND stderr (both reach the serial console) + flush. */
static void cal_log(const char *fmt, ...)
{
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    printf("%s\n", buf); fflush(stdout);
    fprintf(stderr, "%s\n", buf); fflush(stderr);
}

static int parse_cal_file(FILE *f, int *xmin, int *xmax, int *ymin, int *ymax)
{
    char content[512];
    size_t n = fread(content, 1, sizeof(content) - 1, f);
    content[n] = '\0';
    /* Form 1: key=value (xmin=.. xmax=.. ymin=.. ymax=..). */
    static const char *keys[4] = {"xmin", "xmax", "ymin", "ymax"};
    int vals[4] = {0, 0, 0, 0};
    int found = 0;
    for (int i = 0; i < 4; i++) {
        char *p = strstr(content, keys[i]);
        if (p) {
            p += strlen(keys[i]);
            while (*p == ' ' || *p == '\t' || *p == '=') p++;
            char *end = NULL;
            long v = strtol(p, &end, 10);
            if (end != p) { vals[i] = (int)v; found++; }
        }
    }
    if (found == 4) {
        *xmin = vals[0]; *xmax = vals[1]; *ymin = vals[2]; *ymax = vals[3];
        return 1;
    }
    /* Form 2: plain four ints ("1234 3456 567 3456"). */
    if (sscanf(content, "%d %d %d %d", xmin, xmax, ymin, ymax) == 4) return 1;
    return 0;
}

void touch_cal_load(void)
{
    static const char *paths[3] = {
        "./touch_cal.txt", "/usr/bin/touch_cal.txt", "/data/touch_cal.txt",
    };
    for (int i = 0; i < 3; i++) {
        FILE *f = fopen(paths[i], "r");
        if (!f) continue;
        int xmin = 0, xmax = 0, ymin = 0, ymax = 0;
        int ok = parse_cal_file(f, &xmin, &xmax, &ymin, &ymax);
        fclose(f);
        if (ok && xmin < xmax && ymin < ymax
            && xmin >= 0 && xmax <= 4096 && ymin >= 0 && ymax <= 4096
            && (xmax - xmin) >= 100 && (ymax - ymin) >= 100) {
            g_cal_xmin = xmin; g_cal_xmax = xmax;
            g_cal_ymin = ymin; g_cal_ymax = ymax;
            g_cal_loaded = 1;
            snprintf(g_cal_path, sizeof(g_cal_path), "%s", paths[i]);
            char summary[256];
            snprintf(summary, sizeof(summary),
                     "cal: touch_cal.txt %s xmin=%d xmax=%d ymin=%d ymax=%d",
                     paths[i], xmin, xmax, ymin, ymax);
            cal_log("%s", summary);
            log_add(summary);   /* also into the on-screen log box */
            return;
        }
        /* File exists but is unusable: fall back, and keep looking at
         * the next path (a later path may hold a good file). */
        cal_log("cal: touch_cal.txt bad, using 0..4095 (%s)", paths[i]);
        log_add("cal: touch_cal.txt bad, using 0..4095");
    }
    g_cal_loaded = 0;
    g_cal_xmin = 0; g_cal_xmax = 4096; g_cal_ymin = 0; g_cal_ymax = 4096;
    g_cal_path[0] = '\0';
    cal_log("cal: no touch_cal.txt, using 0..4095");
    log_add("cal: no touch_cal.txt, using 0..4095");
}

static int clamp_int(int v, int lo, int hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

/* v2.3: physical -> logical point map -- the SAME transform LVGL's
 * indev_pointer_proc applies (lvgl/src/core/lv_indev.c:346-354), as a
 * pure function, for the serial log line below and for host tests.
 * It is the exact inverse of draw_buf_rotate's display mapping
 * (ROT_90: logical (lx,ly) -> physical (ly, 479-lx); input:
 * physical (px,py) -> logical (479-py, px)). This function must NEVER
 * be applied to data->point in touch_read_cb: LVGL rotates the point
 * itself after read_cb returns, so remapping here would double-rotate
 * and portrait touch would be mirrored/broken. The read_cb keeps
 * delivering PHYSICAL points (calibration stays in physical space,
 * as before); only the log line shows both. */
void touch_phys_to_logical(int px, int py, int *lx, int *ly)
{
    lv_disp_rot_t rot = lv_disp_get_rotation(NULL);
    int x = px, y = py;
    if (rot == LV_DISP_ROT_180 || rot == LV_DISP_ROT_270) {
        x = HOR_RES - px - 1;
        y = VER_RES - py - 1;
    }
    if (rot == LV_DISP_ROT_90 || rot == LV_DISP_ROT_270) {
        int tmp = y;
        y = x;
        x = VER_RES - tmp - 1;
    }
    if (lx) *lx = x;
    if (ly) *ly = y;
}

void touch_read_cb(lv_indev_drv_t *drv, lv_indev_data_t *data)
{
    evdev_read(drv, data);
    if (g_cal_loaded && drv->type == LV_INDEV_TYPE_POINTER) {
        /* evdev_read already mapped raw 0..4096 -> screen; invert it,
         * then apply the runtime calibration range, then clamp. */
        int raw_x = (int)data->point.x * 4096 / HOR_RES;
        int raw_y = (int)data->point.y * 4096 / VER_RES;
        int x = (raw_x - g_cal_xmin) * (HOR_RES - 1) / (g_cal_xmax - g_cal_xmin);
        int y = (raw_y - g_cal_ymin) * (VER_RES - 1) / (g_cal_ymax - g_cal_ymin);
        data->point.x = clamp_int(x, 0, HOR_RES - 1);
        data->point.y = clamp_int(y, 0, VER_RES - 1);
    }
    /* v2.3: NO orientation remap here -- see touch_phys_to_logical
     * above. data->point stays PHYSICAL (0..799 / 0..479); LVGL's
     * indev_pointer_proc rotates it to logical coordinates itself.
     * The calibration inversion above also stays physical: the raw
     * inversion raw_x = point.x * 4096 / HOR_RES is still correct in
     * portrait because the point is physical. */

    /* Touch test log: on press-down, and at most ~1/s while held, so the
     * serial log proves where taps land without flooding it.
     * v2.3: logs BOTH the physical point (what the driver reported)
     * and the logical point (what LVGL will deliver to the widgets,
     * computed with the same transform) -- the board check for the
     * portrait touch mapping. In landscape they are identical. */
    int pressed = (data->state == LV_INDEV_STATE_PR);
    static int was_pressed = 0;
    static long last_log_ms = 0;
    long now = now_ms();
    if (pressed && (!was_pressed || now - last_log_ms >= 1000)) {
        int lx = 0, ly = 0;
        touch_phys_to_logical((int)data->point.x, (int)data->point.y, &lx, &ly);
        fprintf(stderr, "touch: phys x=%d y=%d -> log x=%d y=%d\n",
                (int)data->point.x, (int)data->point.y, lx, ly);
        fflush(stderr);
        last_log_ms = now;
    }
    was_pressed = pressed;
    g_touch_x = data->point.x;
    g_touch_y = data->point.y;
    g_touch_pressed = pressed;
}
