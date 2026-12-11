/* net.h -- see README.md v1.2 file map. */
#ifndef NET_H
#define NET_H
#include "common.h"
int dns_resolve(const char *host, struct in_addr *out);
int sntp_once(const char *host, time_t *out_t);
void *ntp_thread(void *arg);
/* v2.5: one-shot NTP attempt, at most one running at a time (see
 * net.c). Returns 1 when a new attempt was started, 0 when one is
 * already running (no-op) or the thread could not be created. The
 * manual button and the auto-sync-on-connect path share it. */
int ntp_try_once_async(void);

/* v2.15: NTP auto-sync interval persistence (/data/ntp.conf,
 * "interval_min=N"). load() keeps the default (30) when the file is
 * missing and falls back to 30 on an invalid number. */
void ntp_config_load(void);
void ntp_config_save(void);

#endif /* NET_H */
