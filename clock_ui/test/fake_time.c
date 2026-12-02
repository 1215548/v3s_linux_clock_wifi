/* fake_time.c -- LD_PRELOAD shim for host tests that need to drive the
 * app's system-time source (time()). Overrides time() only; everything
 * else (localtime_r, clock_gettime, LVGL tick) is the real libc.
 *   FAKE_TIME_EPOCH=<unix seconds>   read on EVERY call, so the test
 *   can move the clock with setenv() between phases.
 * If unset, returns 0 (1970-01-01) -- the test always sets it.
 * Build: gcc -O1 -shared -fPIC test/fake_time.c -o /tmp/fake_time.so
 * Run:   LD_PRELOAD=/tmp/fake_time.so FAKE_TIME_EPOCH=<n> <test binary>
 * NOTE: only the time() symbol is interposed. Code that reads the
 * clock via clock_gettime() (now_ms) is unaffected, by design. */
#define _GNU_SOURCE
#include <time.h>
#include <stdlib.h>

time_t time(time_t *t)
{
    const char *e = getenv("FAKE_TIME_EPOCH");
    time_t v = e ? (time_t)strtoll(e, NULL, 10) : (time_t)0;
    if (t) *t = v;
    return v;
}
