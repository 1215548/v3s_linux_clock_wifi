/* ui_menu.c -- v2.0: menu is a RING (dial) menu, replacing the v1.9 card
 * carousel. Studied from the Bilibili video "LVGL环形卡盘菜单"
 * (BV1FA4h6dEnP, 2026-11-05): 9 items sit on a circle, drag around the
 * ring to rotate it, release snaps the nearest item to the top (12
 * o'clock), tap an item (or the centre) to open it. The centre shows
 * the selected item's name, like ESP3D's circular_menu component.
 * v2.7: 7 -> 8 items ("AI 对话" inserted before "返回首页", 45 deg
 * spacing; adjacent centres are 2*175*sin(22.5) ~= 134 px apart, card
 * width 100 px, so cards still do not overlap).
 * v2.11: 8 -> 9 items ("天气" inserted before "返回首页", 40 deg
 * spacing; adjacent centres are 2*175*sin(20) ~= 120 px apart, card
 * width 100 px, still no overlap). The initial rotation is +30 deg
 * so item 6 ("AI 对话", base 240 deg) still sits exactly on top at
 * startup, as it did with 8 items.
 * v2.12: 9 -> 10 items ("益智游戏" inserted before "返回首页", 36
 * deg spacing; adjacent centres are 2*175*sin(18) ~= 108 px apart,
 * card width 100 px, still no overlap, 8 px gap). The initial
 * rotation is +54 deg so item 6 ("AI 对话", base 216 deg) still sits
 * exactly on top at startup (6*36 + 54 = 270).
 * v2.17: 10 -> 11 items ("音频设置" inserted before "返回首页",
 * 360/11 deg spacing; adjacent centres are 2*175*sin(360/22) ~=
 * 98.6 px apart, card width 100 px -- the adjacent cards sit ~32.7
 * deg off the top, so their zoom is ~93% (effective width ~93 px),
 * still no overlap). The initial rotation is +74 deg so item 6
 * ("AI 对话", base 6*360/11 = 196.36 deg) still sits on top at
 * startup (196.36 + 74 = 270.36, inside the d<=26 selection band).
 *
 * Geometry (800x480): ring centre (400, 258), radius 175, cards 100x52.
 * v2.1: radius 150 -> 175, cards 116x60 -> 100x52, centre disk 180x100
 * -> 160x90 (user 2026-12-01, first try -- the middle/right button
 * overlap the user will screenshot later may need another round; these
 * numbers are recorded in the README as adjustable). The top "菜单"
 * title and the bottom live touch readout are REMOVED in v2.1, and the
 * top-right 截图 button moved to the global toast. The "拖动旋转" hint
 * moved from y=52 to y=10: at R=175 the top card spans y 57..109, so
 * the old hint position would sit on top of it.
 * Item i base angle = i * 360/RING_N (LVGL trig: 0 deg = 3 o'clock, clockwise).
 * Selection point = top of the ring = 270 deg.
 * Depth: items near the top are full size / opaque; items on the far
 * side shrink and fade (transform_zoom + opa, recomputed on every move).
 * Only 11 small cards move, so a drag costs 11 repositions, no full
 * redraw -- v2.0.3: that claim was wrong for v2.0-v2.0.2 (ring_layout
 * called lv_obj_move_foreground every step, and LVGL invalidates the
 * whole parent on each move -- 20 full screens per drag, see
 * ring_layout). Now moves/styles apply only on change.
 * All 11 items and their targets are unchanged from v1.1-v1.9, plus the
 * v2.7 "AI 对话" (not a scr_* target: it builds/loads its own screen)
 * and the v2.11 "天气" (same: ui_weather.c builds/loads its own screen)
 * and the v2.12 "益智游戏" (same: ui_games.c builds/loads its own
 * screens) and the v2.17 "音频设置" (scr_audio, ui_audio.c). */
#include "common.h"
#include "ui_chat.h"
#include "ui_weather.h"
#include "ui_games.h"
#include <math.h>

/* ring geometry -- v2.1 numbers (see the header comment) */
#define RING_CX 400
#define RING_CY 258
#define RING_R  175
#define RING_CARD_W 100
#define RING_CARD_H 52
#define RING_TOP_DEG 270   /* selection point: 12 o'clock */
#define RING_TAP_MOVE 10   /* px: finger moved less than this = a tap */
/* v2.17: 11 items, 360/11 deg apart. RING_ROT_INIT puts item 6 (AI 对话)
 * on top at startup (6*360/11 + 74 = 270.36). */
#define RING_N 11
#define RING_ROT_INIT 74

static lv_obj_t *g_ring_cards[RING_N];
static lv_obj_t *g_ring_labels[RING_N];
static lv_obj_t *g_ring_centre_btn = NULL;
static lv_obj_t *g_ring_centre_name = NULL;
static lv_obj_t *g_ring_centre_desc = NULL;
static int g_ring_rot = RING_ROT_INIT;   /* global rotation, degrees (unbounded) */
static int g_ring_cur = 0;   /* index of the item nearest the top */

static const char *menu_names[RING_N] = {
    "网络设置", "壁纸设置", "系统说明", "Nes游戏", "设备详情", "时间设置", "AI 对话", "天气", "益智游戏", "音频设置", "返回首页",
};
static const char *menu_descs[RING_N] = {
    "WiFi 扫描与连接", "来源与自动更新", "各功能使用说明",
    "ROM 列表", "进程与磁盘", "NTP 与手动设置", "硅基流动对话", "和风天气 24小时/7日", "五子棋 · 数独", "音量 / 静音 / DAC", "回到时间界面",
};

/* angle of item i at the current rotation, normalised to [0, 360) */
static int ring_item_angle(int i)
{
    int a = (i * 360) / RING_N + g_ring_rot;
    a %= 360;
    if (a < 0) a += 360;
    return a;
}

/* angular distance (0..180) from angle a to the selection point */
static int ring_dist_top(int a)
{
    int d = a - RING_TOP_DEG;
    if (d < 0) d = -d;
    if (d > 180) d = 360 - d;
    return d;
}

static void menu_open_idx(int idx)
{
    /* 注意：菜单在 build_net/build_wp 等之前创建，不能在建菜单时就取 *scr 的值
     *（那时还是 NULL），所以这里用序号在点击时再查全局屏指针。
     * v2.7: idx 6 ("AI 对话") 不是 scr_* 目标 -- 对话屏自己建屏/切屏。
     * v2.11: idx 7 ("天气") 同理 -- 天气屏自己建屏/切屏。
     * v2.12: idx 8 ("益智游戏") 同理 -- 游戏屏自己建屏/切屏。
     * v2.17: idx 9 ("音频设置") 是 scr_audio, idx 10 ("返回首页") 是 scr_time。 */
    lv_obj_t *targets[] = {scr_net, scr_wp, scr_comms, scr_nes, scr_dev, scr_clock, NULL, NULL, NULL, scr_audio, scr_time};
    if (idx < 0 || idx >= RING_N) return;
    if (idx == 6) { ui_chat_show(); return; }
    if (idx == 7) { ui_weather_show(); return; }
    if (idx == 8) { ui_games_show(); return; }
    if (targets[idx]) show(targets[idx]);
}

void menu_item_cb(lv_event_t *e)
{
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    menu_open_idx(idx);
}

/* Reposition all 11 cards on the circle + depth (zoom/opa) + selection.
 * Called on every drag step and on every snap-animation step.
 * v2.0.3 (board 2026-12-01 00:18, symptom D): the old version called
 * lv_obj_move_foreground() for every near-top card on EVERY step -- and
 * LVGL 8.3's lv_obj_move_to_index() ends with lv_obj_invalidate(parent)
 * (lvgl/src/core/lv_obj_tree.c), i.e. the WHOLE 800x480 menu screen,
 * up to 3x per drag step (host-measured: 7,680,000 px = 20 full screens
 * for one 70-degree drag). That is the drag stutter. The band-entry-only
 * version still cost one full screen per band crossing (384,000 px in a
 * single drag step), so the reorder is gone entirely: the z-order is set
 * once at build (build_menu) and never touched during drag/snap. Every
 * style set runs only when its value actually changed (the per-card
 * caches below). Visuals are identical: same final positions, zoom,
 * opacity, border/background and draw order -- only redundant
 * invalidations are gone. */
static int ring_sel[RING_N] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};   /* 1 = selected style (d<=26) */
static int ring_zoom[RING_N] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};  /* last zoom applied */
static int ring_opa[RING_N] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};   /* last opa applied */
static void ring_layout(void)
{
    int best = 0, best_d = 1 << 30;
    for (int i = 0; i < RING_N; i++) {
        int a = ring_item_angle(i);
        int d = ring_dist_top(a);
        if (d < best_d) { best_d = d; best = i; }
        /* trig: lv_trigo_sin/cos take degrees, return x32767 */
        int x = RING_CX + (RING_R * lv_trigo_cos(a)) / 32767;
        int y = RING_CY + (RING_R * lv_trigo_sin(a)) / 32767;
        lv_obj_t *card = g_ring_cards[i];
        lv_obj_set_pos(card, x - RING_CARD_W / 2, y - RING_CARD_H / 2);
        /* depth: top = full size/opaque, far side = ~62% zoom, ~39% opa */
        int zoom = 256 - (d * 96) / 180;
        int opa = 255 - (d * 110) / 180;
        if (zoom != ring_zoom[i]) { ring_zoom[i] = zoom; lv_obj_set_style_transform_zoom(card, zoom, 0); }
        if (opa != ring_opa[i]) {
            ring_opa[i] = opa;
            lv_obj_set_style_opa(card, opa, 0);
            lv_obj_set_style_opa(g_ring_labels[i], opa, 0);
        }
        /* selected item: accent border + brighter background */
        int sel = (d <= 26) ? 1 : 0;
        if (sel != ring_sel[i]) {
            ring_sel[i] = sel;
            if (sel) {
                lv_obj_set_style_border_color(card, lv_color_hex(0x00d4ff), 0);
                lv_obj_set_style_border_width(card, 3, 0);
                lv_obj_set_style_bg_color(card, lv_color_hex(0x24405a), 0);
            } else {
                lv_obj_set_style_border_color(card, lv_color_hex(0x1a2733), 0);
                lv_obj_set_style_border_width(card, 2, 0);
                lv_obj_set_style_bg_color(card, lv_color_hex(0x1a2733), 0);
            }
        }
        /* v2.0.3: NO z-reorder here. The old code moved every near-top
         * card to the foreground on every step, and each move
         * invalidates the WHOLE screen (lv_obj_move_to_index ends with
         * lv_obj_invalidate(parent)) -- host-measured 7,680,000 px for
         * one 70-degree drag. The band-entry-only version still cost
         * one full screen per band crossing (384,000 px in a single
         * drag step). The cards do not overlap -- adjacent centres are
         * ~108 px apart on a 175 px radius, card width 100 px -- so the
         * draw order does not change what the user sees; the z-order
         * is set once at build (build_menu, below) and never touched
         * during drag/snap. */
    }
    if (best != g_ring_cur) {
        g_ring_cur = best;
        if (g_ring_centre_name)
            lv_label_set_text(g_ring_centre_name, menu_names[best]);
        if (g_ring_centre_desc)
            lv_label_set_text(g_ring_centre_desc, menu_descs[best]);
    }
}

/* snap animation: rotate g_ring_rot from its current value to `to`
 * (shortest path, ease-out) so the nearest item lands on the top. */
static void ring_anim_exec(void *var, int32_t v)
{
    (void)var;
    g_ring_rot = (int)v;
    ring_layout();
}

static void ring_snap(void)
{
    /* nearest item to the top, and the signed delta that puts it there */
    int best = 0, best_d = 1 << 30;
    for (int i = 0; i < RING_N; i++) {
        int d = ring_dist_top(ring_item_angle(i));
        if (d < best_d) { best_d = d; best = i; }
    }
    int a = ring_item_angle(best);
    int delta = RING_TOP_DEG - a;
    while (delta > 180) delta -= 360;
    while (delta < -180) delta += 360;
    if (delta == 0) { ring_layout(); return; }
    lv_anim_t anim;
    lv_anim_init(&anim);
    lv_anim_set_var(&anim, NULL);
    lv_anim_set_exec_cb(&anim, ring_anim_exec);
    lv_anim_set_values(&anim, g_ring_rot, g_ring_rot + delta);
    lv_anim_set_time(&anim, 250);
    lv_anim_set_path_cb(&anim, lv_anim_path_ease_out);
    lv_anim_start(&anim);
}

/* --- drag / tap handling on the menu screen ------------------------ */
static int ring_press_angle = 0;   /* finger angle around centre at last step */
static lv_point_t ring_press_pt = {0, 0};
static int ring_moved = 0;         /* px the finger has travelled */
static int ring_dragging = 0;
static int ring_press_valid = 0;

/* finger angle (LVGL convention: 0 = 3 o'clock, clockwise) in [0, 360) */
static int ring_finger_angle(lv_point_t p)
{
    float a = atan2f((float)(p.y - RING_CY), (float)(p.x - RING_CX)) * 57.29578f;
    int deg = (int)(a < 0 ? a + 360.0f : a);
    return deg;
}

static void ring_menu_cb(lv_event_t *e)
{
    /* v2.1: toast gestures first (top-strip pull-down to show, swipe-up
     * / tap-outside to hide). Runs on every code, not just PRESSED --
     * the show is detected on PRESSING/RELEASED. */
    toast_gesture_event(e);
    lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t *indev = lv_indev_get_act();
    if (!indev) return;
    lv_point_t pt;
    lv_indev_get_point(indev, &pt);

    if (code == LV_EVENT_PRESSED) {
        /* v2.1: the toast pull runs first (top-strip swipe down). The
         * ring drag below still sees the same press -- a straight-down
         * pull through x=400 does not rotate the ring (no angle
         * change); a pull off-centre may nudge it a few degrees, and
         * the release snap restores it. */
        lv_anim_del(NULL, ring_anim_exec);   /* stop any running snap */
        ring_press_valid = 1;
        ring_dragging = 0;
        ring_moved = 0;
        ring_press_pt = pt;
        ring_press_angle = ring_finger_angle(pt);
        return;
    }
    if (!ring_press_valid) return;

    if (code == LV_EVENT_PRESSING) {
        int a = ring_finger_angle(pt);
        int delta = a - ring_press_angle;
        while (delta > 180) delta -= 360;
        while (delta < -180) delta += 360;
        if (delta != 0) {
            g_ring_rot += delta;
            ring_press_angle = a;
            ring_layout();
        }
        int dx = pt.x - ring_press_pt.x, dy = pt.y - ring_press_pt.y;
        ring_moved += (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);
        ring_press_pt = pt;
        if (ring_moved > RING_TAP_MOVE) ring_dragging = 1;
        return;
    }
    if (code == LV_EVENT_RELEASED) {
        ring_press_valid = 0;
        if (ring_dragging) {
            ring_snap();
            return;
        }
        /* tap: which card contains the release point? (centre button
         * has its own CLICKED handler, so it is excluded here.) */
        for (int i = 0; i < RING_N; i++) {
            lv_area_t ar;
            lv_obj_get_coords(g_ring_cards[i], &ar);
            if (pt.x >= ar.x1 && pt.x <= ar.x2 && pt.y >= ar.y1 && pt.y <= ar.y2) {
                menu_open_idx(i);
                return;
            }
        }
        /* tap on empty ring area: snap the nearest item to the top */
        ring_snap();
    }
}

static void ring_centre_cb(lv_event_t *e)
{
    (void)e;
    menu_open_idx(g_ring_cur);
}

void build_menu(void)
{
    scr_menu = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr_menu, lv_color_hex(0x101418), 0);
    /* v2.1: NO "菜单" title any more (the ring is the menu), and NO
     * top-right 截图 button (screenshots moved to the global toast). */

    /* decorative ring behind the cards: a thin full-circle arc */
    lv_obj_t *arc = lv_arc_create(scr_menu);
    lv_obj_set_size(arc, RING_R * 2 + 20, RING_R * 2 + 20);
    lv_obj_align(arc, LV_ALIGN_CENTER, 0, RING_CY - VER_RES / 2);
    lv_arc_set_bg_angles(arc, 0, 360);
    lv_arc_set_angles(arc, 0, 0);
    lv_obj_set_style_arc_width(arc, 4, LV_PART_MAIN);
    lv_obj_set_style_arc_color(arc, lv_color_hex(0x1a2733), LV_PART_MAIN);
    lv_obj_set_style_arc_width(arc, 0, LV_PART_INDICATOR);
    lv_obj_remove_style(arc, NULL, LV_PART_KNOB);
    lv_obj_clear_flag(arc, LV_OBJ_FLAG_CLICKABLE);

    /* centre: selected item name (big) + desc + "点此进入" hint.
     * The whole centre disk is a button that opens the selected item.
     * v2.1: disk 180x100 -> 160x90. */
    g_ring_centre_btn = lv_obj_create(scr_menu);
    lv_obj_set_size(g_ring_centre_btn, 160, 90);
    lv_obj_align(g_ring_centre_btn, LV_ALIGN_CENTER, 0, RING_CY - VER_RES / 2);
    lv_obj_set_style_bg_color(g_ring_centre_btn, lv_color_hex(0x141c26), 0);
    lv_obj_set_style_border_color(g_ring_centre_btn, lv_color_hex(0x00d4ff), 0);
    lv_obj_set_style_border_width(g_ring_centre_btn, 2, 0);
    lv_obj_set_style_radius(g_ring_centre_btn, 12, 0);
    lv_obj_set_style_pad_all(g_ring_centre_btn, 0, 0);
    lv_obj_clear_flag(g_ring_centre_btn, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(g_ring_centre_btn, ring_centre_cb, LV_EVENT_CLICKED, NULL);
    g_ring_centre_name = mk_label(g_ring_centre_btn, menu_names[0], FONT_MID, 0x00d4ff, LV_ALIGN_CENTER, 0, -16);
    lv_obj_clear_flag(g_ring_centre_name, LV_OBJ_FLAG_CLICKABLE);
    g_ring_centre_desc = mk_label(g_ring_centre_btn, menu_descs[0], FONT_CJK, 0xaaaaaa, LV_ALIGN_CENTER, 0, 20);
    lv_obj_clear_flag(g_ring_centre_desc, LV_OBJ_FLAG_CLICKABLE);
    /* v2.1: hint moved to y=10 -- at R=175 the top card spans y 57..109,
     * so the old y=52 hint sat on top of it. */
    lv_obj_t *hint = mk_label(scr_menu, "拖动旋转 · 点卡片或中间进入", FONT_CJK, 0x888888, LV_ALIGN_TOP_MID, 0, 10);
    lv_obj_clear_flag(hint, LV_OBJ_FLAG_CLICKABLE);

    for (int i = 0; i < RING_N; i++) {
        lv_obj_t *card = lv_obj_create(scr_menu);
        lv_obj_set_size(card, RING_CARD_W, RING_CARD_H);
        lv_obj_set_style_bg_color(card, lv_color_hex(0x1a2733), 0);
        lv_obj_set_style_border_color(card, lv_color_hex(0x1a2733), 0);
        lv_obj_set_style_border_width(card, 2, 0);
        lv_obj_set_style_radius(card, 10, 0);
        lv_obj_set_style_pad_all(card, 0, 0);
        lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
        /* drag/tap events must bubble up to scr_menu's ring_menu_cb:
         * LVGL 8.3 does NOT bubble events by default. */
        lv_obj_add_flag(card, LV_OBJ_FLAG_EVENT_BUBBLE);
        /* no CLICKED handler on the card itself: tap vs drag is decided
         * in ring_menu_cb (RELEASED on scr_menu), so a drag that ends on
         * a card never opens it by accident. */
        lv_obj_t *t = mk_label(card, menu_names[i], FONT_CJK, 0xffffff, LV_ALIGN_CENTER, 0, 0);
        lv_obj_clear_flag(t, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_clear_flag(t, LV_OBJ_FLAG_SCROLLABLE);
        g_ring_cards[i] = card;
        g_ring_labels[i] = t;
    }

    /* drag / tap on the whole menu screen (events bubble up from cards) */
    lv_obj_add_event_cb(scr_menu, ring_menu_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(scr_menu, ring_menu_cb, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(scr_menu, ring_menu_cb, LV_EVENT_RELEASED, NULL);

    /* v1.9: swipe-down screenshot gesture removed (mis-triggered). */
    /* v2.1: the live touch readout is REMOVED (it was a v1.4 debug aid;
     * the menu is proven working now). ui_poll_cb no longer updates it. */
    /* v2.0.3: z-order is set ONCE here, before the screen is ever
     * shown: the card nearest the top draws above the rest. ring_layout
     * never reorders (a move_foreground invalidates the whole screen,
     * which stuttered the drag). Cards do not overlap, so the order is
     * cosmetic insurance only. */
    {
        int best = 0, best_d = 1 << 30;
        for (int i = 0; i < RING_N; i++) {
            int d = ring_dist_top(ring_item_angle(i));
            if (d < best_d) { best_d = d; best = i; }
        }
        lv_obj_move_foreground(g_ring_cards[best]);
    }
    ring_layout();
}
