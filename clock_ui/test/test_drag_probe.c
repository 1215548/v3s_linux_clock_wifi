/* Probe: which ring_layout operation invalidates the whole screen?
 * Reuses the test_repaint harness (real LVGL 8.3 + real build_menu),
 * then applies each operation of ring_layout() to ONE card at a time
 * and prints the flushed pixels + max rect. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "common.h"

static lv_color_t buf1[800 * 100];
static long flush_px_total = 0, flush_calls = 0;
static lv_area_t flush_max = {0, 0, 0, 0};
static void counting_flush(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *color_p)
{
    (void)color_p;
    long w = (long)area->x2 - area->x1 + 1, h = (long)area->y2 - area->y1 + 1;
    flush_px_total += w * h;
    flush_calls++;
    if (w * h > (long)(flush_max.x2 - flush_max.x1 + 1) * (flush_max.y2 - flush_max.y1 + 1))
        flush_max = *area;
    lv_disp_flush_ready(drv);
}
static lv_point_t stage_pt = {0, 0};
static lv_indev_state_t stage_state = LV_INDEV_STATE_REL;
static void fake_read(lv_indev_drv_t *drv, lv_indev_data_t *data)
{
    (void)drv;
    data->point = stage_pt;
    data->state = stage_state;
}
static void pump_ms(int ms)
{
    for (int i = 0; i < ms / 5; i++) { lv_tick_inc(5); lv_timer_handler(); usleep(200); }
}
static void measure(const char *name, void (*fn)(void))
{
    flush_px_total = 0; flush_calls = 0;
    memset(&flush_max, 0, sizeof flush_max);
    fn();
    pump_ms(200);
    printf("  %-42s px=%8ld calls=%3ld max rect=(%d,%d)-(%d,%d)\n", name,
           flush_px_total, flush_calls,
           (int)flush_max.x1, (int)flush_max.y1, (int)flush_max.x2, (int)flush_max.y2);
}

static lv_obj_t *card0;
static lv_obj_t *centre_name;
static void op_set_pos(void) { lv_obj_set_pos(card0, 300, 200); }
static void op_set_zoom(void) { lv_obj_set_style_transform_zoom(card0, 200, 0); }
static void op_set_opa(void) { lv_obj_set_style_opa(card0, 200, 0); }
static void op_set_border(void) { lv_obj_set_style_border_width(card0, 3, 0); }
static void op_set_bg(void) { lv_obj_set_style_bg_color(card0, lv_color_hex(0x24405a), 0); }
static void op_move_fg(void) { lv_obj_move_foreground(card0); }
static void op_label_opa(void) { lv_obj_set_style_opa(lv_obj_get_child(card0, 0), 200, 0); }
static void op_centre_text(void) { lv_label_set_text(centre_name, "壁纸设置"); }

int main(void)
{
    lv_init();
    static lv_disp_draw_buf_t draw_buf;
    lv_disp_draw_buf_init(&draw_buf, buf1, NULL, 800 * 100);
    static lv_disp_drv_t disp_drv;
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = 800; disp_drv.ver_res = 480;
    disp_drv.flush_cb = counting_flush; disp_drv.draw_buf = &draw_buf;
    lv_disp_drv_register(&disp_drv);
    static lv_indev_drv_t indev_drv;
    lv_indev_drv_init(&indev_drv);
    indev_drv.type = LV_INDEV_TYPE_POINTER;
    indev_drv.read_cb = fake_read;
    lv_indev_drv_register(&indev_drv);

    build_boot(); build_conn(); build_time(); build_menu();
    build_net(); build_wp(); build_comms(); build_nes();
    build_dev(); build_clock();
    lv_scr_load(scr_menu);
    pump_ms(1000);
    /* children of scr_menu: 0=title, 1=shot btn, 2=arc, 3=centre btn,
     * 4=hint label, 5..11=cards */
    card0 = lv_obj_get_child(scr_menu, 5);
    centre_name = lv_obj_get_child(lv_obj_get_child(scr_menu, 3), 0);
    printf("card0 coords: "); { lv_area_t ar; lv_obj_get_coords(card0, &ar); printf("(%d,%d)-(%d,%d)\n", (int)ar.x1, (int)ar.y1, (int)ar.x2, (int)ar.y2); }

    measure("set_pos (one card)", op_set_pos);
    measure("set_style_transform_zoom 200 (one card)", op_set_zoom);
    measure("set_style_opa 200 (one card)", op_set_opa);
    measure("set_style_border_width 3 (one card)", op_set_border);
    measure("set_style_bg_color (one card)", op_set_bg);
    measure("move_foreground (one card)", op_move_fg);
    measure("set_style_opa on card label", op_label_opa);
    measure("centre name label set_text", op_centre_text);
    return 0;
}
