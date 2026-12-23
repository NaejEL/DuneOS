/*
 * WiFi soft-AP link driver — see wifi_ap_netif.h. It registers "ap0" with the netdev
 * registry (netdev.h), which owns the lwIP interface, its address and its DHCP server;
 * this file is the link (transmit, receive, carrier) and the WIFI-AP-01 defaults.
 *
 * Threads: the transmit runs on lwIP's TCP/IP thread, the RX callback on the WiFi
 * driver's task.
 */

#include "wifi_ap_netif.h"

#include "duneos/hal_wifi.h"
#include "duneos/klog.h"
#include "duneos/netdev.h"
#include "duneos/netmem.h"
#include "duneos/wifi.h"

#include "lwip/ip4_addr.h"

#include <errno.h>
#include <string.h>

#define TAG "duneos/wifi-ap"

/* Above the station and any wired link: the AP has no gateway, so it never carries
 * the default route, and the metric only orders the listing. */
#define AP_METRIC 700

static int           s_h = -1;
static volatile bool s_started;
static bool          s_defaults;   /* this start applied the WIFI-AP-01 address and pool */

static int ap_tx(void *ctx, const uint8_t *frame, size_t len)
{
    (void)ctx;
    return hal_wifi_ap_tx_packet(frame, len);
}

static void ap_rx_cb(const uint8_t *data, size_t len, void *ctx)
{
    (void)ctx;
    if (!s_started || s_h < 0) return;
    netdev_rx(s_h, data, len);
}

int wifi_ap_netif_register(const uint8_t mac[6])
{
    if (s_h >= 0) return 0;

    netdev_desc_t d = {
        .name   = "ap0",
        .type   = NETDEV_WIFI_AP,
        .mtu    = 1500,
        .flags  = NETDEV_F_TRANSIENT,
        .method = NETDEV_ADDR_NONE,
        .metric = AP_METRIC,
        .tx     = ap_tx,
    };
    memcpy(d.mac, mac, sizeof(d.mac));
    int h = netdev_register(&d);
    if (h < 0) {
        klog_e(TAG, "netdev register: %d", h);
        return h == -ENOSPC || h == -EEXIST ? h : -EIO;
    }
    s_h = h;
    return 0;
}

static int apply_defaults(void)
{
    /* The defaults replace whatever a daemon left: a server runs on the old address,
     * which cannot change under it. */
    netdev_dhcps_stop(s_h);
    int rc = netdev_set_addr(s_h, WIFI_AP_IP, WIFI_AP_NETMASK);
    if (rc == 0) rc = netdev_dhcps_start(s_h, WIFI_AP_POOL_FIRST, WIFI_AP_POOL_LAST, false);
    return rc;
}

int wifi_ap_netif_start(const uint8_t mac[6], bool link_only)
{
    if (s_started) return -EBUSY;

    int rc = wifi_ap_netif_register(mac);
    if (rc != 0) return rc;

    /* Set before the interface appears: a forced kill of the owner anywhere after it
     * must still find the interface linked and have the teardown remove it. */
    s_started  = true;
    s_defaults = !link_only;

    netmem_mark_t step = netmem_begin();
    rc = hal_wifi_set_ap_rx_cb(ap_rx_cb, NULL);
    if (rc == 0 && !link_only) rc = apply_defaults();
    if (rc == 0) rc = netdev_set_carrier(s_h, true);
    if (rc != 0) {
        klog_e(TAG, "ap interface start: %d", rc);
        wifi_ap_netif_stop();
        return rc;
    }
    netmem_end(NETMEM_STEP_AP_ADDRESSED, "ap0", step);
    return 0;
}

void wifi_ap_netif_stop(void)
{
    if (!s_started) return;
    s_started = false;

    hal_wifi_set_ap_rx_cb(NULL, NULL);
    netdev_set_carrier(s_h, false);
    if (s_defaults) {
        s_defaults = false;
        netdev_dhcps_stop(s_h);
        /* A daemon that addressed the interface after the start (ifupdown) keeps its address
         * across the restart that follows. */
        netdev_info_t in;
        if (netdev_info(s_h, &in) != 0 || in.ip == WIFI_AP_IP) netdev_set_addr(s_h, 0, 0);
    }
}

int wifi_ap_netif_lease(const uint8_t mac[6], char ip[16])
{
    uint32_t addr = 0;
    ip[0] = '\0';
    if (!s_started || s_h < 0 || netdev_dhcps_lease(s_h, mac, &addr) != 0) return -ENOENT;

    ip4_addr_t a = { .addr = addr };
    ip4addr_ntoa_r(&a, ip, 16);
    return 0;
}

void wifi_ap_netif_address(char ip[16], char netmask[16])
{
    ip[0] = netmask[0] = '\0';
    netdev_info_t in;
    if (s_h < 0 || netdev_info(s_h, &in) != 0 || !in.ip) return;

    ip4_addr_t a = { .addr = in.ip }, m = { .addr = in.mask };
    ip4addr_ntoa_r(&a, ip, 16);
    ip4addr_ntoa_r(&m, netmask, 16);
}
