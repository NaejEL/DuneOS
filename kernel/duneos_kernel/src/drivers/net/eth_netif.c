/*
 * eth0 on the interface registry — see eth_netif.h. Written against the Ethernet
 * HAL's data-path seam only: no SDK type, no lwIP call.
 */

#include "eth_netif.h"

#include "duneos/hal_eth.h"
#include "duneos/klog.h"
#include "duneos/netdev.h"

#include <errno.h>
#include <string.h>

#define TAG "duneos/eth0"

#define ETH_METRIC 100

static int s_h = -1;

static int eth_tx(void *ctx, const uint8_t *frame, size_t len)
{
    (void)ctx;
    return duneos_hal_eth_tx(frame, len);
}

static void on_rx(const uint8_t *head, size_t head_len, const uint8_t *tail, size_t tail_len)
{
    if (s_h < 0) return;
    if (!head) netdev_rx_lost(s_h, (uint32_t)head_len);
    else (void)netdev_rx_split(s_h, head, head_len, tail, tail_len);
}

static void on_link(bool up, uint32_t speed_mbps, bool full_duplex)
{
    if (up)
        klog_i(TAG, "link up %lu Mbps %s-duplex", (unsigned long)speed_mbps,
               full_duplex ? "full" : "half");
    else
        klog_i(TAG, "link down");
    if (s_h < 0) return;
    int rc = netdev_set_carrier(s_h, up);
    if (rc != 0) klog_w(TAG, "carrier %s: %d", up ? "up" : "down", rc);
}

static int eth_admin(void *ctx, bool up)
{
    (void)ctx;
    return up ? duneos_hal_eth_start() : duneos_hal_eth_stop();
}

int eth_netif_attach(void)
{
    if (s_h >= 0) return -EEXIST;

    int rc = netdev_stack_start();
    if (rc != 0) return rc;

    netdev_desc_t d;
    memset(&d, 0, sizeof(d));
    d.name   = "eth0";
    d.type   = NETDEV_ETHERNET;
    d.mtu    = 1500;
    d.flags  = 0;
    d.method = NETDEV_ADDR_DHCP;
    d.metric = ETH_METRIC;
    d.tx     = eth_tx;
    rc = duneos_hal_eth_get_mac(d.mac);
    if (rc != 0) return rc < 0 ? rc : -EIO;

    const int h = netdev_register(&d);
    if (h < 0) return h;
    s_h = h;

    (void)netdev_set_admin_hook(h, eth_admin, NULL);
    duneos_hal_eth_set_rx_callback(on_rx);
    duneos_hal_eth_set_link_callback(on_link);
    return 0;
}
