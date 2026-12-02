/* LD_PRELOAD shim for the host screenshot test: fakes /dev/fb0.
 * - open("/dev/fb0") -> opens $FB_SHIM_FILE (a regular file filled with a
 *   known 800x480x4 BGRA test pattern); mmap() on a regular file works.
 * - ioctl(fd, FBIOGET_VSCREENINFO) -> fills xres=800, yres=480, bpp=32.
 * Only intercepts the fb0 fd; everything else passes through. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>

#define FBIOGET_VSCREENINFO 0x4600

static int fb_fd = -1;
static int (*real_open)(const char *, int, ...) = NULL;
static int (*real_ioctl)(int, unsigned long, ...) = NULL;

int open(const char *path, int flags, ...)
{
    if (!real_open) real_open = dlsym(RTLD_NEXT, "open");
    mode_t mode = 0;
    if (flags & O_CREAT) { va_list ap; va_start(ap, flags); mode = va_arg(ap, mode_t); va_end(ap); }
    if (strcmp(path, "/dev/fb0") == 0) {
        const char *f = getenv("FB_SHIM_FILE");
        int fd = real_open(f ? f : "/tmp/fb_pattern.bin", O_RDONLY);
        if (fd >= 0) fb_fd = fd;
        return fd;
    }
    return real_open(path, flags, mode);
}
int open64(const char *path, int flags, ...)
{
    if (!real_open) real_open = dlsym(RTLD_NEXT, "open64");
    mode_t mode = 0;
    if (flags & O_CREAT) { va_list ap; va_start(ap, flags); mode = va_arg(ap, mode_t); va_end(ap); }
    if (strcmp(path, "/dev/fb0") == 0) {
        const char *f = getenv("FB_SHIM_FILE");
        int fd = real_open(f ? f : "/tmp/fb_pattern.bin", O_RDONLY);
        if (fd >= 0) fb_fd = fd;
        return fd;
    }
    return real_open(path, flags, mode);
}
int ioctl(int fd, unsigned long request, ...)
{
    if (!real_ioctl) real_ioctl = dlsym(RTLD_NEXT, "ioctl");
    va_list ap; va_start(ap, request);
    void *arg = va_arg(ap, void *);
    va_end(ap);
    if (fd == fb_fd && request == FBIOGET_VSCREENINFO && arg) {
        /* struct fb_var_screeninfo: xres@0, yres@4, ..., bits_per_pixel@24 */
        memset(arg, 0, 160);
        ((unsigned int *)arg)[0] = 800;
        ((unsigned int *)arg)[1] = 480;
        ((unsigned int *)arg)[6] = 32;
        return 0;
    }
    return real_ioctl(fd, request, arg);
}
