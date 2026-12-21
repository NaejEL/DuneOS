#pragma once

/*
 * Host stand-in for the slice of ESP-IDF's dhcpserver component that
 * arch/xtensa_esp32s3/hal/hal_lwip_dhcps.c names. The functions are the test's own
 * (tests/host/test_lwip_dhcps.c): they record what the HAL asked of them.
 */

#include <stdbool.h>
#include <stdint.h>

#include "lwip/ip4_addr.h"
#include "lwip/netif.h"

typedef struct dhcps dhcps_t;

typedef struct {
    bool       enable;
    ip4_addr_t start_ip;
    ip4_addr_t end_ip;
} dhcps_lease_t;

typedef uint8_t dhcps_offer_t;

#include "dhcpserver/dhcpserver_options.h"

dhcps_t *dhcps_new(void);
void     dhcps_delete(dhcps_t *dhcps);
err_t    dhcps_start(dhcps_t *dhcps, struct netif *netif, ip4_addr_t ip);
err_t    dhcps_stop(dhcps_t *dhcps, struct netif *netif);
int      dhcps_set_option_info(dhcps_t *dhcps, uint8_t op_id, void *opt_info, uint32_t opt_len);
bool     dhcp_search_ip_on_mac(dhcps_t *dhcps, uint8_t *mac, ip4_addr_t *ip);
