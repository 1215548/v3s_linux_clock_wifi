/* dbg.c -- v1.5-dbg only (see dbg.h). */
#include "dbg.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <unistd.h>
#include <signal.h>

void dbg_tr(int n, const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int m = snprintf(buf, sizeof(buf), "[init %02d] ", n);
    vsnprintf(buf + m, sizeof(buf) - (size_t)m, fmt, ap);
    va_end(ap);
    fprintf(stderr, "%s\n", buf);
    fflush(stderr);
}

/* Bisect fix for the silent [CRASH]: the old handler used snprintf()
 * (not async-signal-safe -- it can itself fault if the crash corrupted
 * stdio/heap state) and ran on the faulting thread's stack, so a stack
 * overflow / corrupted-stack fault could never print anything. Now the
 * handler runs on a dedicated alternate stack (sigaltstack + SA_ONSTACK)
 * and formats with write() only -- no snprintf, no stdio, no malloc. */
static char altstack_mem[64 * 1024];

static char *crash_puts(char *p, const char *s) { while (*s) *p++ = *s++; return p; }
static char *crash_puti(char *p, int v)
{
    char t[16]; int i = 0;
    if (v == 0) { *p++ = '0'; return p; }
    if (v < 0) { *p++ = '-'; v = -v; }
    while (v > 0) { t[i++] = (char)('0' + v % 10); v /= 10; }
    while (i > 0) *p++ = t[--i];
    return p;
}
static char *crash_puthex(char *p, unsigned long v)
{
    static const char h[] = "0123456789abcdef";
    char t[16]; int i = 0;
    if (v == 0) { *p++ = '0'; return p; }
    while (v > 0) { t[i++] = h[v & 0xf]; v >>= 4; }
    while (i > 0) *p++ = t[--i];
    return p;
}

static void crash_handler(int sig, siginfo_t *info, void *ctx)
{
    (void)ctx;
    char buf[256];
    char *p = buf;
    p = crash_puts(p, "[CRASH] signal ");
    p = crash_puti(p, sig);
    p = crash_puts(p, " (");
    p = crash_puts(p, sig == SIGSEGV ? "SIGSEGV" : sig == SIGBUS ? "SIGBUS" :
        sig == SIGABRT ? "SIGABRT" : sig == SIGILL ? "SIGILL" : "other");
    p = crash_puts(p, ") fault addr=0x");
    p = crash_puthex(p, (unsigned long)(info ? info->si_addr : (void *)0));
    p = crash_puts(p, " -- last [init NN] line above is the step that crashed\n");
    if (p > buf) { ssize_t w = write(STDERR_FILENO, buf, (size_t)(p - buf)); (void)w; }
    _exit(128 + sig);
}

void dbg_install_crash_handler(void)
{
    stack_t ss;
    ss.ss_sp = altstack_mem;
    ss.ss_size = sizeof(altstack_mem);
    ss.ss_flags = 0;
    sigaltstack(&ss, NULL);
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = crash_handler;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGBUS, &sa, NULL);
    sigaction(SIGABRT, &sa, NULL);
    sigaction(SIGILL, &sa, NULL);
}
