/* dbg.h -- v1.5-dbg only (this file does not exist in v1.5).
 * Per-step init tracing + crash handler, same scheme as the v1.1-dbg
 * package (main_clock_dbg.c), ported to the v1.5 modular tree.
 * TR(n, ...) prints "[init NN] ..." to stderr, unbuffered, so the last
 * line on the serial console is the step that crashed. The crash
 * handler prints "[CRASH] signal N fault addr=0x..." and _exit()s.
 * Nothing here changes app behaviour; it only logs. */
#ifndef DBG_H
#define DBG_H

void dbg_tr(int n, const char *fmt, ...);
void dbg_install_crash_handler(void);

/* Short alias used at the call sites. */
#define TR(n, ...) dbg_tr((n), __VA_ARGS__)

#endif /* DBG_H */
