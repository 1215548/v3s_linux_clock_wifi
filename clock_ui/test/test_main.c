/* Host ASan harness for v3s_clock_ui: stubs fbdev/evdev, runs the real app main
 * in a thread for N seconds, then SIGINTs it. Any segfault/ASan error aborts. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <pthread.h>
#include "lvgl/lvgl.h"
#include "lv_drivers/display/fbdev.h"
#include "lv_drivers/indev/evdev.h"

int clock_app_main(int argc, char **argv);
void fbdev_init(void) { printf("[stub] fbdev_init\n"); }
void fbdev_dbg_info(void) { printf("[stub] fbdev_dbg_info\n"); }
void fbdev_flush(lv_disp_drv_t * drv, const lv_area_t * area, lv_color_t * color_p) { (void)drv; (void)area; (void)color_p; lv_disp_flush_ready(drv); }
bool evdev_set_file(char * dev) { printf("[stub] evdev_set_file %s\n", dev); return true; }
void evdev_init(void) { printf("[stub] evdev_init\n"); }
void evdev_read(lv_indev_drv_t * drv, lv_indev_data_t * data) { (void)drv; data->state = LV_INDEV_STATE_REL; data->point.x = 0; data->point.y = 0; }

static void *app_thread(void *arg) { char *argv[] = {"v3s_clock_ui", NULL}; clock_app_main(1, argv); return NULL; }
int main(int argc, char **argv) {
    int secs = argc > 1 ? atoi(argv[1]) : 20;
    pthread_t th; pthread_create(&th, NULL, app_thread, NULL);
    sleep(secs);
    printf("[harness] %ds elapsed, sending SIGINT\n", secs);
    raise(SIGINT);
    pthread_join(th, NULL);
    printf("[harness] app exited cleanly\n");
    return 0;
}
