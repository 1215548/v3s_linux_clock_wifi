/* ui_time.c -- v2.1 home screen.
 *
 * v2.1 changes (user 2026-12-01):
 *  - tap-to-menu REMOVED. The menu opens ONLY via a swipe starting
 *    within 40px of the right edge (x >= 760) moving left (>= 60px,
 *    mostly horizontal). A tap anywhere else shows a bottom hint
 *    "从右边缘左滑进入菜单" for 3s; when the time/date position is
 *    不显示, the tap ALSO temporarily reveals the time/date (centred)
 *    for the same 3s.
 *  - the per-screen top-right 截图 button is GONE (screenshots live
 *    in the global toast now), and with it the CLICKED-stop-bubbling
 *    guard it needed.
 *  - the static bottom hint "点屏幕或右边缘左滑进入菜单" is GONE (it
 *    described the old tap-to-menu); the hint is transient now.
 *  - time/date styling: true backdrop blur is NOT available in LVGL
 *    8.3 software rendering, so a semi-transparent dark rounded-rect
 *    scrim sits behind the text plus a subtle text shadow (an offset
 *    dark copy of each label). The scrim + labels move with the
 *    position option from the toast (home_apply_time_pos).
 *  - v2.9: the scrim is fully transparent now (bg_opa 0 -- the object
 *    stays, so its geometry + the hidden/reveal logic are unchanged);
 *    the font colour comes from the toast "时间颜色" dropdown
 *    (home_apply_time_color, ui.conf time_color=, default 灰).
 *  - the old LV_EVENT_GESTURE handler is replaced by explicit
 *    PRESSED/RELEASED point tracking: the gesture direction API fires
 *    on any left swipe anywhere, but the v2.1 rule needs the swipe to
 *    START at the right edge, which only raw points can prove.
 *  - the toast pull (top-strip swipe down) runs through
 *    toast_gesture_event(), called first from the same handler.
 */
#include "common.h"
#include "wallpaper.h"
#include "screenshot.h"
#include "dbg.h"

static lv_obj_t *g_home_hint = NULL;
static long home_hint_until = 0;   /* ms deadline for hint + reveal */
static int home_revealed = 0;      /* 1 = time/date temporarily shown while pos==HIDDEN */

/* place a label box (fixed size + text align, so later text changes of
 * the same length never move it) */
static void home_place(lv_obj_t *l, int x, int y, int w, int h, lv_text_align_t al)
{
    lv_obj_set_pos(l, x, y);
    lv_obj_set_size(l, w, h);
    lv_obj_set_style_text_align(l, al, 0);
}

/* v2.9: home time/date font colours, indexed by TIME_COLOR_*.
 * Only the two real labels follow the choice; the shadow copies stay
 * dark (they lift light colours off the wallpaper and are a faint
 * offset behind dark ones). */
static const uint32_t home_time_colors[TIME_COLOR_COUNT] = {
    0xffffff, /* 白 */
    0xd9d9d9, /* 浅灰 */
    0x808080, /* 灰 (default) */
    0x555555, /* 深灰 */
    0x000000, /* 黑 */
    0xff0000, /* 红 */
    0xffff00, /* 黄 */
    0x00ff00, /* 绿 */
    0x0000ff, /* 蓝 */
};

void home_apply_time_color(void)
{
    if (!g_time_label || !g_date_label) return;
    int c = g_time_color;
    if (c < 0 || c >= TIME_COLOR_COUNT) c = TIME_COLOR_GRAY;
    lv_color_t col = lv_color_hex(home_time_colors[c]);
    lv_obj_set_style_text_color(g_time_label, col, 0);
    lv_obj_set_style_text_color(g_date_label, col, 0);
}

void home_apply_time_pos(void)
{
    if (!g_time_label || !g_time_scrim) return;
    home_apply_time_color();
    int pos = g_time_pos;
    if (pos == TIME_POS_HIDDEN && !home_revealed) {
        lv_obj_add_flag(g_time_scrim, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(g_time_label, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(g_date_label, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(g_time_label_shadow, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(g_date_label_shadow, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    /* reveal-while-hidden shows the time/date centred */
    int show_pos = (pos == TIME_POS_HIDDEN) ? TIME_POS_CENTER : pos;
    lv_obj_clear_flag(g_time_scrim, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(g_time_label, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(g_date_label, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(g_time_label_shadow, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(g_date_label_shadow, LV_OBJ_FLAG_HIDDEN);
    /* fonts: the top status-bar row uses the smaller 28px fonts */
    const lv_font_t *tf = (show_pos == TIME_POS_TOP) ? &lv_font_montserrat_28 : FONT_BIG;
    lv_obj_set_style_text_font(g_time_label, tf, 0);
    lv_obj_set_style_text_font(g_time_label_shadow, tf, 0);
    lv_obj_set_style_text_font(g_date_label, FONT_MID, 0);
    lv_obj_set_style_text_font(g_date_label_shadow, FONT_MID, 0);
    if (g_orient_portrait) {
        /* v2.3: portrait home (logical 480x800). Same four positions,
         * re-laid out for the tall screen; the TOP row uses the 16px
         * CJK font for the date so it fits in 260px. */
        switch (show_pos) {
        case TIME_POS_CENTER:
            lv_obj_set_pos(g_time_scrim, 30, 310);
            lv_obj_set_size(g_time_scrim, 420, 180);
            lv_obj_set_style_radius(g_time_scrim, 16, 0);
            home_place(g_time_label, 30, 338, 420, 56, LV_TEXT_ALIGN_CENTER);
            home_place(g_date_label, 30, 410, 420, 36, LV_TEXT_ALIGN_CENTER);
            home_place(g_time_label_shadow, 32, 340, 420, 56, LV_TEXT_ALIGN_CENTER);
            home_place(g_date_label_shadow, 32, 412, 420, 36, LV_TEXT_ALIGN_CENTER);
            break;
        case TIME_POS_BL:
            lv_obj_set_pos(g_time_scrim, 12, 692);
            lv_obj_set_size(g_time_scrim, 420, 96);
            lv_obj_set_style_radius(g_time_scrim, 12, 0);
            home_place(g_time_label, 24, 698, 396, 56, LV_TEXT_ALIGN_LEFT);
            home_place(g_date_label, 24, 750, 396, 36, LV_TEXT_ALIGN_LEFT);
            home_place(g_time_label_shadow, 26, 700, 396, 56, LV_TEXT_ALIGN_LEFT);
            home_place(g_date_label_shadow, 26, 752, 396, 36, LV_TEXT_ALIGN_LEFT);
            break;
        case TIME_POS_BR:
            lv_obj_set_pos(g_time_scrim, 48, 692);
            lv_obj_set_size(g_time_scrim, 420, 96);
            lv_obj_set_style_radius(g_time_scrim, 12, 0);
            home_place(g_time_label, 60, 698, 396, 56, LV_TEXT_ALIGN_RIGHT);
            home_place(g_date_label, 60, 750, 396, 36, LV_TEXT_ALIGN_RIGHT);
            home_place(g_time_label_shadow, 62, 700, 396, 56, LV_TEXT_ALIGN_RIGHT);
            home_place(g_date_label_shadow, 62, 752, 396, 36, LV_TEXT_ALIGN_RIGHT);
            break;
        case TIME_POS_TOP:
        default:
            lv_obj_set_style_text_font(g_date_label, FONT_CJK, 0);
            lv_obj_set_style_text_font(g_date_label_shadow, FONT_CJK, 0);
            lv_obj_set_pos(g_time_scrim, 0, 0);
            lv_obj_set_size(g_time_scrim, PORTRAIT_W, 40);
            lv_obj_set_style_radius(g_time_scrim, 0, 0);
            home_place(g_date_label, 12, 8, 260, 28, LV_TEXT_ALIGN_LEFT);
            home_place(g_time_label, 280, 4, 188, 32, LV_TEXT_ALIGN_RIGHT);
            home_place(g_date_label_shadow, 14, 10, 260, 28, LV_TEXT_ALIGN_LEFT);
            home_place(g_time_label_shadow, 282, 6, 188, 32, LV_TEXT_ALIGN_RIGHT);
            break;
        }
        return;
    }
    switch (show_pos) {
    case TIME_POS_CENTER:
        lv_obj_set_pos(g_time_scrim, 170, 140);
        lv_obj_set_size(g_time_scrim, 460, 180);
        lv_obj_set_style_radius(g_time_scrim, 16, 0);
        home_place(g_time_label, 170, 168, 460, 56, LV_TEXT_ALIGN_CENTER);
        home_place(g_date_label, 170, 240, 460, 36, LV_TEXT_ALIGN_CENTER);
        home_place(g_time_label_shadow, 172, 170, 460, 56, LV_TEXT_ALIGN_CENTER);
        home_place(g_date_label_shadow, 172, 242, 460, 36, LV_TEXT_ALIGN_CENTER);
        break;
    case TIME_POS_BL:
        lv_obj_set_pos(g_time_scrim, 12, 372);
        lv_obj_set_size(g_time_scrim, 420, 96);
        lv_obj_set_style_radius(g_time_scrim, 12, 0);
        home_place(g_time_label, 24, 378, 396, 56, LV_TEXT_ALIGN_LEFT);
        home_place(g_date_label, 24, 430, 396, 36, LV_TEXT_ALIGN_LEFT);
        home_place(g_time_label_shadow, 26, 380, 396, 56, LV_TEXT_ALIGN_LEFT);
        home_place(g_date_label_shadow, 26, 432, 396, 36, LV_TEXT_ALIGN_LEFT);
        break;
    case TIME_POS_BR:
        lv_obj_set_pos(g_time_scrim, 368, 372);
        lv_obj_set_size(g_time_scrim, 420, 96);
        lv_obj_set_style_radius(g_time_scrim, 12, 0);
        home_place(g_time_label, 380, 378, 396, 56, LV_TEXT_ALIGN_RIGHT);
        home_place(g_date_label, 380, 430, 396, 36, LV_TEXT_ALIGN_RIGHT);
        home_place(g_time_label_shadow, 382, 380, 396, 56, LV_TEXT_ALIGN_RIGHT);
        home_place(g_date_label_shadow, 382, 432, 396, 36, LV_TEXT_ALIGN_RIGHT);
        break;
    case TIME_POS_TOP:
    default:
        lv_obj_set_pos(g_time_scrim, 0, 0);
        lv_obj_set_size(g_time_scrim, HOR_RES, 40);
        lv_obj_set_style_radius(g_time_scrim, 0, 0);
        home_place(g_date_label, 16, 6, 500, 32, LV_TEXT_ALIGN_LEFT);
        home_place(g_time_label, 484, 6, 300, 32, LV_TEXT_ALIGN_RIGHT);
        home_place(g_date_label_shadow, 18, 8, 500, 32, LV_TEXT_ALIGN_LEFT);
        home_place(g_time_label_shadow, 486, 8, 300, 32, LV_TEXT_ALIGN_RIGHT);
        break;
    }
}

/* called from ui_poll_cb (scr_time branch) every 200ms tick: hide the
 * hint and end a temporary reveal once the 3s deadline passes. */
void home_hint_tick(long now)
{
    if (!home_hint_until) return;
    if (now < home_hint_until) return;
    home_hint_until = 0;
    if (g_home_hint) lv_obj_add_flag(g_home_hint, LV_OBJ_FLAG_HIDDEN);
    if (home_revealed) {
        home_revealed = 0;
        home_apply_time_pos();
    }
}

static lv_point_t home_press_pt = {0, 0};
static int home_press_valid = 0;

static void home_time_cb(lv_event_t *e)
{
    toast_gesture_event(e);   /* top-strip pull-down / swipe-up / tap-outside */
    lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t *indev = lv_indev_get_act();
    if (!indev) return;
    lv_point_t pt;
    lv_indev_get_point(indev, &pt);
    if (code == LV_EVENT_PRESSED) {
        home_press_pt = pt;
        home_press_valid = 1;
        return;
    }
    if (!home_press_valid) return;
    if (code == LV_EVENT_RELEASED) {
        home_press_valid = 0;
        int dx = pt.x - home_press_pt.x, dy = pt.y - home_press_pt.y;
        int ady = dy < 0 ? -dy : dy;
        /* right-edge swipe left -> menu (only when it starts within
         * 40px of the right edge: x>=760 landscape, x>=440 portrait) */
        if (home_press_pt.x >= (g_orient_portrait ? 440 : 760) && dx <= -60 && ady < 60) {
            show(scr_menu);
            return;
        }
        /* tap (small movement) -> hint 3s; reveal time/date if hidden */
        if (dx > -12 && dx < 12 && dy > -12 && dy < 12) {
            if (g_home_hint) lv_obj_clear_flag(g_home_hint, LV_OBJ_FLAG_HIDDEN);
            if (g_time_pos == TIME_POS_HIDDEN && !home_revealed) {
                home_revealed = 1;
                home_apply_time_pos();
            }
            home_hint_until = now_ms() + 3000;
        }
    }
}

void build_time(void)
{
    scr_time = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr_time, lv_color_hex(0x101418), 0);
    g_time_bg = lv_img_create(scr_time);
    lv_obj_set_size(g_time_bg, HOR_RES, VER_RES);
    lv_obj_align(g_time_bg, LV_ALIGN_TOP_LEFT, 0, 0);
    /* v1.9: show the persisted current wallpaper; fall back to the
     * web-upload file only when nothing was ever set.
     * v2.3: wp_home_bg_apply() loads the CURRENT of the active home
     * orientation (and sizes the img to it; solid fill when no CURRENT
     * exists yet). The legacy letter-less upload fallback applies in
     * landscape only, and only when no CURRENT file exists -- a
     * portrait home never shows a landscape upload. */
    char cur0[256];
    wp_current_path(g_orient_portrait, cur0, sizeof(cur0));
    if (!g_orient_portrait && !file_exists(cur0) && file_exists(WALLPAPER_PATH)) {
        if (load_truecolor(WALLPAPER_PATH) && g_wp_px) lv_img_set_src(g_time_bg, &g_wp_dsc);
    } else {
        wp_home_bg_apply();
    }
    /* scrim first (behind the text), then the shadow copies, then the
     * real labels -- child order is the draw order. All four labels
     * start with the current time so home_apply_time_pos() can measure
     * them at their real size. */
    g_time_scrim = lv_obj_create(scr_time);
    lv_obj_set_style_bg_color(g_time_scrim, lv_color_hex(0x000000), 0);
    /* v2.9: transparent background -- the scrim object stays (its
     * geometry drives the position layout + the hidden/reveal logic),
     * but it no longer darkens the wallpaper behind the text. */
    lv_obj_set_style_bg_opa(g_time_scrim, 0, 0);
    lv_obj_set_style_border_width(g_time_scrim, 0, 0);
    lv_obj_set_style_radius(g_time_scrim, 16, 0);
    lv_obj_clear_flag(g_time_scrim, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(g_time_scrim, LV_OBJ_FLAG_SCROLLABLE);
    time_t now = time(NULL); struct tm tmv; localtime_r(&now, &tmv);
    char tb[16];
    snprintf(tb, sizeof(tb), "%02d:%02d:%02d", tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
    g_time_label_shadow = lv_label_create(scr_time);
    lv_label_set_text(g_time_label_shadow, tb);
    lv_obj_set_style_text_color(g_time_label_shadow, lv_color_hex(0x000000), 0);
    lv_obj_set_style_text_opa(g_time_label_shadow, 160, 0);
    lv_obj_clear_flag(g_time_label_shadow, LV_OBJ_FLAG_CLICKABLE);
    g_date_label_shadow = lv_label_create(scr_time);
    lv_obj_set_style_text_color(g_date_label_shadow, lv_color_hex(0x000000), 0);
    lv_obj_set_style_text_opa(g_date_label_shadow, 160, 0);
    lv_obj_clear_flag(g_date_label_shadow, LV_OBJ_FLAG_CLICKABLE);
    g_time_label = lv_label_create(scr_time);
    lv_label_set_text(g_time_label, tb);
    /* v2.9: creation-time colours are the default (灰); the real
     * colour comes from home_apply_time_color() via
     * home_apply_time_pos() just below. */
    lv_obj_set_style_text_color(g_time_label, lv_color_hex(0x808080), 0);
    lv_obj_clear_flag(g_time_label, LV_OBJ_FLAG_CLICKABLE);
    g_date_label = lv_label_create(scr_time);
    lv_obj_set_style_text_color(g_date_label, lv_color_hex(0x808080), 0);
    lv_obj_clear_flag(g_date_label, LV_OBJ_FLAG_CLICKABLE);
    /* transient hint, hidden until a tap shows it for 3s */
    g_home_hint = mk_label(scr_time, "从右边缘左滑进入菜单", FONT_CJK, 0xaaaaaa, LV_ALIGN_BOTTOM_MID, 0, -16);
    lv_obj_clear_flag(g_home_hint, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(g_home_hint, LV_OBJ_FLAG_HIDDEN);
    home_apply_time_pos();
    lv_obj_add_event_cb(scr_time, home_time_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(scr_time, home_time_cb, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(scr_time, home_time_cb, LV_EVENT_RELEASED, NULL);
}
