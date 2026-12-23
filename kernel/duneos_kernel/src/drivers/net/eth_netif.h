#pragma once

/*
 * The wired link's driver unit for the interface registry (ADR 079): it registers
 * `eth0`, takes frames and link events from the Ethernet HAL's data-path seam
 * (duneos/hal_eth.h) and gives the stack's frames back to it. Everything else (the
 * lwIP netif, the address, the method, the metric, the gateway, the default route)
 * is the registry's; this unit holds none of it, so a carrier change cannot change
 * a setting an `ifup` stanza made.
 */

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Register eth0 (Ethernet, not transient, DHCP and metric 100 until a daemon acts,
 * the HAL's MAC) and hook the HAL's receive and link callbacks. Starts the stack
 * when no link has. 0 or -errno: -EEXIST when already attached.
 */
int eth_netif_attach(void);

#ifdef __cplusplus
}
#endif
