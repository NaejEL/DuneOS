#pragma once

/*
 * Ethernet ioctl API for /dev/eth0.
 *
 * Deprecated. Linux has no /dev/eth0 and no such requests (ADR 083 section 4: a
 * non-Linux name needs a written reason). Use, on any socket fd:
 *   - the hardware address: SIOCGIFHWADDR (<net/if.h>);
 *   - the link: IFF_RUNNING from getifaddrs() or SIOCGIFFLAGS, or
 *     SIOCETHTOOL with ETHTOOL_GLINK (<linux/ethtool.h>).
 * Reason it stays: no Linux equivalent existed when it shipped; it is kept for apps
 * built against this header and for a board whose eth0 is not in the interface
 * registry yet (ifconfig falls back to it only there). Removal: the node, ETH_GET_*
 * and the duneos_eth_get_info export go in the first release after the wired link
 * is in the registry on every board that has one, with an ABI version bump.
 *
 * Part of the public DuneOS SDK; include it in app code as:
 *   #include <duneos/eth_ioctl.h>
 *
 * Usage pattern:
 *   int fd = open("/dev/eth0", O_RDWR);
 *   uint8_t mac[6];
 *   ioctl(fd, ETH_GET_MAC, mac);
 *   eth_link_status_t st;
 *   ioctl(fd, ETH_GET_LINK_STATUS, &st);
 */

#include <stdint.h>
#include <stdbool.h>

/* ioctl() is exported by the kernel ABI; declare it here for -nostdlib apps. */
extern int ioctl(int fd, unsigned long request, ...);

#define ETH_GET_MAC         0x01   /* arg: uint8_t[6]          */
#define ETH_GET_LINK_STATUS 0x02   /* arg: eth_link_status_t * */

typedef struct {
    bool     up;
    uint32_t speed_mbps;
    bool     full_duplex;
} eth_link_status_t;
