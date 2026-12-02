/* nes.h -- see README.md v1.2 file map. */
#ifndef NES_H
#define NES_H
#include "common.h"
int nes_swipe_exit(pid_t child);
int nes_swipe_exit_fd(pid_t child, int fd);
void launch_nes(const char *rom);

#endif /* NES_H */
