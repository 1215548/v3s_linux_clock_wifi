#define _DEFAULT_SOURCE

#include <stdio.h>
#include <unistd.h> /* usleep, access */
#include <stdlib.h> /* exit */

/* LED sysfs 路径数组，根据设备树 label 定义 */
const char* leds[] = {
    "/sys/class/leds/licheepi:blue:usr/brightness",
    "/sys/class/leds/licheepi:green:usr/brightness",
    "/sys/class/leds/licheepi:red:usr/brightness"
};

/* 写 LED 值，1 点亮，0 熄灭；打不开返回 -1，不刷 perror */
int set_led(const char* path, int value) {
    FILE *f = fopen(path, "w");
    if (!f) {
        return -1;
    }
    fprintf(f, "%d", value);
    fclose(f);
    return 0;
}

int main(void) {
    int num_leds = sizeof(leds) / sizeof(leds[0]);
    int i;
    int alive = 0;

    /* 启动时检查：三个灯一个都不在（如 leds 节点被禁掉给 MMC1 用），
       直接静默退出，不再每 0.5 秒刷 No such file or directory */
    for (i = 0; i < num_leds; i++) {
        if (access(leds[i], F_OK) == 0) {
            alive++;
        }
    }
    if (alive == 0) {
        return 0;
    }

    while (1) {
        int failed = 0;
        for (i = 0; i < num_leds; i++) {
            if (set_led(leds[i], 1) != 0) {
                failed++;
            } else {
                usleep(500000); /* 0.5 秒延时 */
                if (set_led(leds[i], 0) != 0) {
                    failed++;
                }
            }
        }
        /* 一整轮三个灯全写失败，说明灯已不在，直接退出，不刷屏 */
        if (failed >= num_leds) {
            return 0;
        }
    }

    return 0;
}
