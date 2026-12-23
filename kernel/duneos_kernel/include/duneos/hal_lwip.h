#pragma once

/*
 * lwIP start seam. The ESP-IDF implementation
 * (arch/xtensa_esp32s3/hal/lwip_start_idf.c) also seeds the TCP initial
 * sequence numbers with IDF's hook; a port with another stack supplies its
 * own. No lwIP or SDK type appears here.
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Start lwIP's TCP/IP thread and return once it runs. 0 on success, -ENOMEM
 * or -ETIMEDOUT otherwise (ADR 001). Returns 0 without starting anything when a
 * TCP/IP thread already runs, whoever started it.
 */
int hal_lwip_start(void);

/*
 * DHCP server seam, one server per interface. `netif` is the stack's interface
 * handle, opaque here; every address is an IPv4 address as lwIP stores it
 * (network byte order in a uint32_t). The server hands out first_ip..last_ip;
 * with HAL_LWIP_DHCPS_ROUTER it offers `ip` as the router, otherwise no router,
 * and it offers no DNS server either way. The calls run the server's work on the
 * TCP/IP thread and return once it is done, within HAL_LWIP_CALL_TIMEOUT_MS: the
 * request block and its completion are the driver's own, so a caller deleted
 * while it waits leaves nothing for the TCP/IP thread to write into. 0 or -errno:
 * -EEXIST when a server already runs on that interface, -EBUSY when an earlier
 * request is still pending, -ENOMEM, -EINVAL, -ETIMEDOUT (the request completes
 * by itself).
 */
#define HAL_LWIP_DHCPS_ROUTER   0x1u

#ifndef HAL_LWIP_CALL_TIMEOUT_MS
#define HAL_LWIP_CALL_TIMEOUT_MS  5000
#endif
#ifndef HAL_LWIP_SLOT_WAIT_MS
#define HAL_LWIP_SLOT_WAIT_MS     250
#endif

int hal_lwip_dhcps_start(void *netif, uint32_t ip, uint32_t netmask,
                         uint32_t first_ip, uint32_t last_ip, unsigned flags);

/* Stop the server of `netif` and release it. Not an error when none runs. */
int hal_lwip_dhcps_stop(void *netif);

/* A deleted task owned the request block without having posted it: release it.
 * Returns how many requests were released (0 or 1). The supervisor's reap path
 * calls it through netdev_task_reap(). */
int hal_lwip_task_reap(const void *task);

/* The address the server of `netif` leased to mac: 0 and *ip set, or -ENOENT. */
int hal_lwip_dhcps_lease(void *netif, const uint8_t mac[6], uint32_t *ip);

/*
 * lwIP's own counters, for the calibration build only (the probe build, never
 * shipped): one row per memp pool and one for the heap, as the stack keeps them.
 * -EOPNOTSUPP when the stack was built without statistics.
 */
#define HAL_LWIP_STATS_POOLS 24

typedef struct {
    char     name[16];
    uint32_t avail, used, max, err;
} hal_lwip_stat_row_t;

typedef struct {
    unsigned            npools;
    hal_lwip_stat_row_t pool[HAL_LWIP_STATS_POOLS];
    int                 has_mem;
    hal_lwip_stat_row_t mem;
} hal_lwip_stats_t;

int hal_lwip_stats(hal_lwip_stats_t *out);

#ifdef __cplusplus
}
#endif
