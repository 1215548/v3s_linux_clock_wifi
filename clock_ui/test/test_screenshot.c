/* Host test for v1.5 save_screenshot_bmp/ppm -- runs the real screenshot.c
 * against a fake /dev/fb0 (see test/fb_shim.c, LD_PRELOAD) inside a private
 * mount namespace where /data is a tmpfs, so the host is untouched.
 * Exit 0 = both files written. Pixel-level checks are done by the caller
 * (python3 + PIL) on the files in /data/screenshots/. */
#include <stdio.h>
#include "screenshot.h"

int main(void)
{
    char bmp[256], ppm[256];
    int ok_bmp = save_screenshot_bmp(bmp, sizeof(bmp));
    int ok_ppm = save_screenshot_ppm(ppm, sizeof(ppm));
    printf("bmp: ok=%d path=%s err=%s\n", ok_bmp, bmp, screenshot_last_error());
    printf("ppm: ok=%d path=%s err=%s\n", ok_ppm, ppm, screenshot_last_error());
    return (ok_bmp && ok_ppm) ? 0 : 1;
}
