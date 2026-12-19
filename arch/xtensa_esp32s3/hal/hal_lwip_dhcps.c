/*
 * ESP-IDF's DHCP server behind hal_lwip.h (WIFI-AP-01). The only file that
 * names dhcpserver: the portable soft-AP interface (wifi_ap_netif.c) calls the
 * hal_lwip_dhcps_* seam and never sees these types.
 *
 * lwIP's core locking is off and dhcpserver makes raw lwIP calls (udp_new,
 * sys_timeout), so every entry runs on the TCP/IP thread through
 * tcpip_api_call(); called from any other task they corrupt lwIP silently.
 */
#include "duneos/hal_lwip.h"

#include "dhcpserver/dhcpserver.h"
#include "dhcpserver/dhcpserver_options.h"
#include "lwip/ip4_addr.h"
#include "lwip/netif.h"
#include "lwip/priv/tcpip_priv.h"
#include "lwip/tcpip.h"

#include <errno.h>
#include <string.h>

static dhcps_t *s_dhcps;

struct dhcps_call {
    struct tcpip_api_call_data api;
    struct netif *netif;
    uint32_t      ip, netmask, first, last;
    const uint8_t *mac;
    uint32_t      leased;
    int           rc;
};

static err_t start_on_tcpip(struct tcpip_api_call_data *d)
{
    struct dhcps_call *c = (struct dhcps_call *)d;
    if (s_dhcps) { c->rc = -EBUSY; return ERR_OK; }

    dhcps_t *s = dhcps_new();
    if (!s) { c->rc = -ENOMEM; return ERR_OK; }

    ip4_addr_t mask  = { .addr = c->netmask };
    dhcps_lease_t pool = {
        .enable   = true,
        .start_ip = { .addr = c->first },
        .end_ip   = { .addr = c->last },
    };
    dhcps_offer_t none = 0;
    dhcps_set_option_info(s, SUBNET_MASK, &mask, sizeof(mask));
    dhcps_set_option_info(s, REQUESTED_IP_ADDRESS, &pool, sizeof(pool));
    dhcps_set_option_info(s, ROUTER_SOLICITATION_ADDRESS, &none, sizeof(none));
    dhcps_set_option_info(s, DOMAIN_NAME_SERVER, &none, sizeof(none));

    ip4_addr_t ip = { .addr = c->ip };
    if (dhcps_start(s, c->netif, ip) != ERR_OK) {
        dhcps_delete(s);
        c->rc = -EINVAL;
        return ERR_OK;
    }
    s_dhcps = s;
    c->rc = 0;
    return ERR_OK;
}

static err_t stop_on_tcpip(struct tcpip_api_call_data *d)
{
    struct dhcps_call *c = (struct dhcps_call *)d;
    if (s_dhcps) {
        dhcps_stop(s_dhcps, c->netif);
        dhcps_delete(s_dhcps);
        s_dhcps = NULL;
    }
    c->rc = 0;
    return ERR_OK;
}

static err_t lease_on_tcpip(struct tcpip_api_call_data *d)
{
    struct dhcps_call *c = (struct dhcps_call *)d;
    ip4_addr_t ip;
    uint8_t mac[6];
    memcpy(mac, c->mac, sizeof(mac));
    if (s_dhcps && dhcp_search_ip_on_mac(s_dhcps, mac, &ip)) {
        c->leased = ip.addr;
        c->rc = 0;
    } else {
        c->rc = -ENOENT;
    }
    return ERR_OK;
}

int hal_lwip_dhcps_start(void *netif, uint32_t ip, uint32_t netmask,
                         uint32_t first_ip, uint32_t last_ip)
{
    if (!netif) return -EINVAL;
    struct dhcps_call c = { .netif = netif, .ip = ip, .netmask = netmask,
                            .first = first_ip, .last = last_ip };
    if (tcpip_api_call(start_on_tcpip, &c.api) != ERR_OK) return -EIO;
    return c.rc;
}

int hal_lwip_dhcps_stop(void *netif)
{
    struct dhcps_call c = { .netif = netif };
    if (tcpip_api_call(stop_on_tcpip, &c.api) != ERR_OK) return -EIO;
    return c.rc;
}

int hal_lwip_dhcps_lease(const uint8_t mac[6], uint32_t *ip)
{
    if (!mac || !ip) return -EINVAL;
    struct dhcps_call c = { .mac = mac };
    if (tcpip_api_call(lease_on_tcpip, &c.api) != ERR_OK) return -EIO;
    if (c.rc == 0) *ip = c.leased;
    return c.rc;
}
