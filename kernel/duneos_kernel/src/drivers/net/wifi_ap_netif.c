/*
 * WiFi soft-AP lwIP interface — see wifi_ap_netif.h.
 *
 * Threads: linkoutput runs on lwIP's TCP/IP thread, the RX callback on the WiFi
 * driver's task. lwIP's core locking is off, so every state change made from a
 * non-TCP/IP thread goes through netifapi_*, which marshals it to that thread.
 */

#include "wifi_ap_netif.h"

#include "duneos/hal_lwip.h"
#include "duneos/hal_wifi.h"
#include "duneos/klog.h"

#include "lwip/etharp.h"
#include "lwip/ip4_addr.h"
#include "lwip/netif.h"
#include "lwip/netifapi.h"
#include "lwip/pbuf.h"
#include "lwip/tcpip.h"

#include <errno.h>
#include <string.h>

#define TAG "duneos/wifi-ap"

/* Static storage, never a stack local on a boot path (LEG-37). */
static struct netif s_ap_netif;
static uint8_t      s_hwaddr[6];
static volatile bool s_started;

static err_t ap_linkoutput(struct netif *nif, struct pbuf *p)
{
    (void)nif;
    if (p->len == p->tot_len)
        return hal_wifi_ap_tx_packet((const uint8_t *)p->payload, p->tot_len) == 0
                   ? ERR_OK : ERR_IF;

    struct pbuf *flat = pbuf_clone(PBUF_RAW, PBUF_RAM, p);
    if (!flat) return ERR_MEM;
    int rc = hal_wifi_ap_tx_packet((const uint8_t *)flat->payload, flat->tot_len);
    pbuf_free(flat);
    return rc == 0 ? ERR_OK : ERR_IF;
}

static void ap_rx_cb(const uint8_t *data, size_t len, void *ctx)
{
    (void)ctx;
    if (!s_started || len == 0 || len > UINT16_MAX) return;

    struct pbuf *p = pbuf_alloc(PBUF_RAW, (u16_t)len, PBUF_POOL);
    if (!p) return;
    if (pbuf_take(p, data, (u16_t)len) != ERR_OK) {
        pbuf_free(p);
        return;
    }
    if (s_ap_netif.input(p, &s_ap_netif) != ERR_OK) pbuf_free(p);
}

static err_t ap_netif_init(struct netif *nif)
{
    nif->name[0]    = 'a';
    nif->name[1]    = 'p';
    nif->output     = etharp_output;
    nif->linkoutput = ap_linkoutput;
    nif->mtu        = 1500;
    nif->hwaddr_len = sizeof(s_hwaddr);
    memcpy(nif->hwaddr, s_hwaddr, sizeof(s_hwaddr));
    nif->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP |
                 NETIF_FLAG_ETHERNET | NETIF_FLAG_IGMP;
#if LWIP_NETIF_HOSTNAME
    nif->hostname = "duneos";
#endif
    return ERR_OK;
}

int wifi_ap_netif_start(const uint8_t mac[6])
{
    if (s_started) return -EBUSY;

    memset(&s_ap_netif, 0, sizeof(s_ap_netif));
    memcpy(s_hwaddr, mac, sizeof(s_hwaddr));

    ip4_addr_t ip   = { .addr = WIFI_AP_IP };
    ip4_addr_t mask = { .addr = WIFI_AP_NETMASK };
    /* Set before the add: a forced kill of the owner anywhere after it must
     * still find the netif linked and have the teardown remove it. */
    s_started = true;
    if (netifapi_netif_add(&s_ap_netif, &ip, &mask, IP4_ADDR_ANY4, NULL,
                           ap_netif_init, tcpip_input) != ERR_OK) {
        s_started = false;
        klog_e(TAG, "netif_add failed");
        return -EIO;
    }
    netifapi_netif_set_up(&s_ap_netif);
    netifapi_netif_set_link_up(&s_ap_netif);

    int rc = hal_wifi_set_ap_rx_cb(ap_rx_cb, NULL);
    if (rc == 0)
        rc = hal_lwip_dhcps_start(&s_ap_netif, WIFI_AP_IP, WIFI_AP_NETMASK,
                                  WIFI_AP_POOL_FIRST, WIFI_AP_POOL_LAST);
    if (rc != 0) {
        klog_e(TAG, "ap interface start: %d", rc);
        wifi_ap_netif_stop();
        return rc;
    }
    return 0;
}

void wifi_ap_netif_stop(void)
{
    if (!s_started) return;
    s_started = false;

    hal_lwip_dhcps_stop(&s_ap_netif);
    hal_wifi_set_ap_rx_cb(NULL, NULL);
    netifapi_netif_set_link_down(&s_ap_netif);
    netifapi_netif_remove(&s_ap_netif);
}

int wifi_ap_netif_lease(const uint8_t mac[6], char ip[16])
{
    uint32_t addr = 0;
    ip[0] = '\0';
    if (!s_started || hal_lwip_dhcps_lease(mac, &addr) != 0) return -ENOENT;

    ip4_addr_t a = { .addr = addr };
    ip4addr_ntoa_r(&a, ip, 16);
    return 0;
}
