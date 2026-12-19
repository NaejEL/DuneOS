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
 * or -ETIMEDOUT otherwise (ADR 001). Call it once: a second call would start a
 * second thread.
 */
int hal_lwip_start(void);

/*
 * DHCP server seam. `netif` is the stack's interface handle, opaque here; every
 * address is an IPv4 address as lwIP stores it (network byte order in a
 * uint32_t). The server hands out first_ip..last_ip, with no router and no DNS
 * server in its offers. The calls run the server's work on the TCP/IP thread
 * and return once it is done. 0 or -errno (-EBUSY when a server already runs,
 * -ENOMEM, -EINVAL).
 */
int hal_lwip_dhcps_start(void *netif, uint32_t ip, uint32_t netmask,
                         uint32_t first_ip, uint32_t last_ip);

/* Stop the server and release it. Not an error when none runs. */
int hal_lwip_dhcps_stop(void *netif);

/* The address the server leased to mac: 0 and *ip set, or -ENOENT. */
int hal_lwip_dhcps_lease(const uint8_t mac[6], uint32_t *ip);

#ifdef __cplusplus
}
#endif
