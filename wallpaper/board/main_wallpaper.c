/* V3s LVGL 壁纸演示 -- 800x480, 32bpp fbdev + NS2009 触摸
 * 壁纸来源：手机浏览器上传的 /data/wallpaper.truecolor
 *   格式：800x480 LVGL TRUE_COLOR 32bpp 裸像素，无文件头、无压缩，
 *   每像素 4 字节（内存顺序 B,G,R,A，对应 lv_color32_t），
 *   共 800*480*4 = 1,536,000 字节，由网页端 canvas 打包生成。
 *   刻意不用 RGB888：已核对 LVGL 8.3 源码，lv_img_cf_get_px_size()
 *   对 RGB888 返回 0，软件渲染也没有 RGB888 分支，用它会黑屏。
 * 为什么用裸像素而不用 PNG：
 *   1. 现有 lv_conf.h 里 LV_USE_PNG=0、LV_USE_FS_STDIO=0，LVGL 读不了 PNG 文件，
 *      开 PNG 解码要加 lodepng + 文件系统驱动，还要改 lv_conf；
 *   2. LVGL 堆 LV_MEM_SIZE 只有 512KB，一张 800x480 解码图放不下；
 *      这里用系统 malloc（64MB 内存里 1.2MB 没问题），只把指针交给 LVGL。
 * 行为：启动读一次；之后每 2 秒看一次文件 mtime，手机上传新壁纸后
 *   2 秒内自动换，不用重启程序。
 * 编译：把本文件拷到 v3s_lvgl_demo/ 下改名 main.c，再 ./build.sh
 * 运行：先退 NES（共用 /dev/fb0），./lvgl_demo，Ctrl-C 退出。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <signal.h>
#include <time.h>
#include <sys/stat.h>
#include "lvgl/lvgl.h"
#include "lv_drivers/display/fbdev.h"
#include "lv_drivers/indev/evdev.h"

#define HOR_RES 800
#define VER_RES 480
#define WALLPAPER_PATH "/data/wallpaper.truecolor"
#define WALLPAPER_SIZE (HOR_RES * VER_RES * 4)   /* TRUE_COLOR 32bpp: 1536000 */

static volatile int g_running = 1;
static lv_obj_t *g_bg_img;
static lv_obj_t *g_status_label;
static lv_img_dsc_t g_dsc;        /* 描述符常驻，data 指向系统 malloc 的缓冲 */
static uint8_t *g_px = NULL;      /* 壁纸像素缓冲（系统堆，不是 LVGL 堆） */
static time_t g_mtime = 0;

static void on_sigint(int sig) { (void)sig; g_running = 0; }

/* 读壁纸文件，成功返回 1（g_px/g_dsc 已更新），失败返回 0 */
static int load_wallpaper(void)
{
    struct stat st;
    if (stat(WALLPAPER_PATH, &st) != 0) return 0;
    if (st.st_size != WALLPAPER_SIZE) {
        printf("wallpaper: size %ld != %d, ignored\n", (long)st.st_size, WALLPAPER_SIZE);
        return 0;
    }
    FILE *f = fopen(WALLPAPER_PATH, "rb");
    if (!f) return 0;
    uint8_t *buf = (uint8_t *)malloc(WALLPAPER_SIZE);
    if (!buf) { fclose(f); return 0; }
    if (fread(buf, 1, WALLPAPER_SIZE, f) != WALLPAPER_SIZE) {
        free(buf); fclose(f); return 0;
    }
    fclose(f);
    free(g_px);                 /* 换掉旧图，避免每次上传都漏 1.2MB */
    g_px = buf;
    g_mtime = st.st_mtime;
    memset(&g_dsc, 0, sizeof(g_dsc));
    g_dsc.header.cf = LV_IMG_CF_TRUE_COLOR;
    g_dsc.header.w = HOR_RES;
    g_dsc.header.h = VER_RES;
    g_dsc.data_size = WALLPAPER_SIZE;
    g_dsc.data = g_px;
    return 1;
}

/* 每 2 秒跑一次：文件变了就重载并刷新 */
static void wallpaper_poll_cb(lv_timer_t *t)
{
    (void)t;
    struct stat st;
    if (stat(WALLPAPER_PATH, &st) != 0) return;
    if (st.st_mtime == g_mtime && g_px) return;   /* 没变，不动 */
    if (load_wallpaper()) {
        lv_img_set_src(g_bg_img, &g_dsc);
        char *ts = ctime(&g_mtime);
        if (ts) ts[strcspn(ts, "\r\n")] = '\0';   /* ctime 自带换行，去掉 */
        lv_label_set_text_fmt(g_status_label, "壁纸已更新 %s", ts ? ts : "");
        printf("wallpaper: reloaded, mtime=%ld\n", (long)g_mtime);
    }
}

static void build_ui(void)
{
    lv_obj_t *scr = lv_scr_act();

    /* 底层：全屏壁纸图（没壁纸时就是黑底） */
    g_bg_img = lv_img_create(scr);
    lv_obj_set_size(g_bg_img, HOR_RES, VER_RES);
    lv_obj_align(g_bg_img, LV_ALIGN_TOP_LEFT, 0, 0);
    if (load_wallpaper()) {
        lv_img_set_src(g_bg_img, &g_dsc);
        printf("wallpaper: loaded %s (%d bytes)\n", WALLPAPER_PATH, WALLPAPER_SIZE);
    } else {
        lv_obj_set_style_bg_color(scr, lv_color_hex(0x101418), 0);
        printf("wallpaper: no %s yet, solid background\n", WALLPAPER_PATH);
    }

    /* 顶层：一行半透明状态条，证明控件叠在壁纸上面 */
    lv_obj_t *bar = lv_obj_create(scr);
    lv_obj_set_size(bar, HOR_RES, 44);
    lv_obj_align(bar, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_50, 0);
    lv_obj_set_style_border_width(bar, 0, 0);
    lv_obj_set_style_radius(bar, 0, 0);

    g_status_label = lv_label_create(bar);
    lv_label_set_text(g_status_label, g_px ? "壁纸已加载 · 手机上传新图后 2 秒自动换"
                                           : "无壁纸 · 手机打开 V3s 网页上传一张图");
    lv_obj_set_style_text_color(g_status_label, lv_color_hex(0xffffff), 0);
    lv_obj_align(g_status_label, LV_ALIGN_LEFT_MID, 16, 0);

    lv_timer_create(wallpaper_poll_cb, 2000, NULL);
}

/* ---- 以下 init 与 v3s_lvgl_demo/main.c 相同（fbdev + NS2009 evdev） ---- */
static int find_touch_device(char *out, size_t len)
{
    FILE *f = fopen("/proc/bus/input/devices", "r");
    if (!f) return 0;
    char line[256];
    int in_touch = 0, found = 0;
    while (fgets(line, sizeof(line), f)) {
        if (line[0] == '\n') { in_touch = 0; continue; }
        if (strstr(line, "N: Name=") &&
            (strcasestr(line, "ns2009") || strcasestr(line, "touch")))
            in_touch = 1;
        if (in_touch && strstr(line, "H: Handlers=")) {
            char *e = strstr(line, "event");
            if (e) {
                int n = atoi(e + 5);
                snprintf(out, len, "/dev/input/event%d", n);
                found = 1;
                break;
            }
        }
    }
    fclose(f);
    return found;
}

int main(int argc, char **argv)
{
    (void)argc; (void)argv;
    signal(SIGINT, on_sigint);
    signal(SIGTERM, on_sigint);

    lv_init();
    fbdev_init();

    static lv_color_t buf1[HOR_RES * 100];
    static lv_disp_draw_buf_t draw_buf;
    lv_disp_draw_buf_init(&draw_buf, buf1, NULL, HOR_RES * 100);

    static lv_disp_drv_t disp_drv;
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = HOR_RES;
    disp_drv.ver_res = VER_RES;
    disp_drv.flush_cb = fbdev_flush;
    disp_drv.draw_buf = &draw_buf;
    lv_disp_drv_register(&disp_drv);

    const char *touch_dev = getenv("LVGL_TOUCH_DEV");
    char auto_path[32] = "";
    if (touch_dev && evdev_set_file((char *)touch_dev)) {
        printf("touch: %s\n", touch_dev);
    } else if (find_touch_device(auto_path, sizeof(auto_path)) &&
               evdev_set_file(auto_path)) {
        printf("touch: %s (from /proc/bus/input/devices)\n", auto_path);
    } else {
        int found = 0;
        static const int order[] = {2, 0, 1, 3, 4, 5};
        for (int k = 0; k < 6 && !found; k++) {
            char path[32];
            snprintf(path, sizeof(path), "/dev/input/event%d", order[k]);
            if (evdev_set_file(path)) { printf("touch: %s\n", path); found = 1; }
        }
        if (!found) printf("touch: no evdev device found, running display-only\n");
    }
    evdev_init();

    static lv_indev_drv_t indev_drv;
    lv_indev_drv_init(&indev_drv);
    indev_drv.type = LV_INDEV_TYPE_POINTER;
    indev_drv.read_cb = evdev_read;
    lv_indev_drv_register(&indev_drv);

    build_ui();
    printf("LVGL wallpaper demo running on /dev/fb0 800x480, Ctrl-C to quit\n");

    while (g_running) {
        lv_tick_inc(5);
        lv_timer_handler();
        usleep(5000);
    }
    free(g_px);
    return 0;
}
