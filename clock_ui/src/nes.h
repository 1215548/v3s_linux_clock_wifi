/* nes.h -- see README.md v1.2 file map. */
#ifndef NES_H
#define NES_H
#include "common.h"
int nes_swipe_exit(pid_t child);
int nes_swipe_exit_fd(pid_t child, int fd);
void launch_nes(const char *rom);

/* v2.16: FCEUX integration helpers (nes.c). Testable units so the host
 * test can drive the launch flow with fake binaries:
 *  - nes_ensure_uinput(): make sure /dev/uinput exists (insmod the
 *    module if the device is missing and the .ko is found). Returns 1
 *    if the device exists afterwards, 0 if not -- 0 does NOT block the
 *    game from starting (nespad just cannot work without it).
 *  - nes_start_pad(): fork/exec nespad (no args: default blink).
 *    Returns the daemon pid, or -1 if it could not be started.
 *  - nes_stop_pad(pid): SIGTERM, 1s grace, then SIGKILL (same pattern
 *    as the swipe kill in nes_swipe_exit_fd). No-op for pid <= 0.
 *  - nes_kill_child(pid): the SIGTERM + 1s + SIGKILL helper shared by
 *    the swipe kill and nes_stop_pad.
 *  - nes_set_shell(fn): inject the shell runner (default run_cmd).
 *    Host tests inject a recorder so the insmod command is observed
 *    without running it.
 * Path overrides for host tests (env, unset on the board):
 *  NES_TEST_FCEUX_PATH / NES_TEST_NESPAD_PATH / NES_TEST_UINPUT_DEV /
 *  NES_TEST_UINPUT_KO / NES_TEST_PAD_WAIT_MS (pad-ready wait, ms) /
 *  NES_TEST_MUSIC_DIR / NES_TEST_MUSIC_EXE (v2.19 music mode). */
int nes_ensure_uinput(void);
pid_t nes_start_pad(void);
void nes_stop_pad(pid_t pad);
void nes_kill_child(pid_t pid);
void nes_set_shell(int (*fn)(const char *cmd));

#endif /* NES_H */
