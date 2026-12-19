/*
 * WiFi STA lwIP interface — see wifi_netif.h.
 *
 * Threads: linkoutput and the ext callback run on lwIP's TCP/IP thread, the RX
 * callback on the WiFi driver's task, the hal event callback on the event task.
 * lwIP's core locking is off, so every state change made from a non-TCP/IP
 * thread goes through netifapi_*, which marshals it to the TCP/IP thread.
 */

#include "wifi_netif.h"

#include "duneos/hal_wifi.h"
#include "duneos/klog.h"
#include "duneos/osal.h"

#include "lwip/dhcp.h"
#include "lwip/etharp.h"
#include "lwip/ip4_addr.h"
#include "lwip/netif.h"
#include "lwip/netifapi.h"
#include "lwip/pbuf.h"
#include "lwip/tcpip.h"

#include <errno.h>
#include <string.h>

#define TAG "duneos/wifi"

static osal_spinlock_t       s_mux            = OSAL_SPINLOCK_INIT;
static bool                  s_connecting     = false;
static wifi_connect_result_t s_connect_result = WIFI_CONNECT_NONE;
static bool                  s_have_ip        = false;   /* level-triggered IP flag */
static osal_sem_t            s_connect_sem    = NULL;    /* per-connect-attempt signal */
static osal_sem_t            s_netif_sem      = NULL;    /* wakes wifi_netif_wait_ip */
static duneos_net_info_t     s_info;

/* Static storage, never a stack local on a boot path (LEG-37). */
static struct netif          s_wlan_netif;
static uint8_t               s_hwaddr[6];
static bool                  s_attached;
NETIF_DECLARE_EXT_CALLBACK(s_ext_cb)

static err_t wlan_linkoutput(struct netif *nif, struct pbuf *p)
{
    (void)nif;
    if (p->len == p->tot_len)
        return hal_wifi_tx_packet((const uint8_t *)p->payload, p->tot_len) == 0
                   ? ERR_OK : ERR_IF;

    /* The radio takes one contiguous span; lwIP normally hands one already
     * (LWIP_NETIF_TX_SINGLE_PBUF), a chain is the fallback. */
    struct pbuf *flat = pbuf_clone(PBUF_RAW, PBUF_RAM, p);
    if (!flat) return ERR_MEM;
    int rc = hal_wifi_tx_packet((const uint8_t *)flat->payload, flat->tot_len);
    pbuf_free(flat);
    return rc == 0 ? ERR_OK : ERR_IF;
}

static void wlan_rx_cb(const uint8_t *data, size_t len, void *ctx)
{
    (void)ctx;
    if (len == 0 || len > UINT16_MAX) return;

    struct pbuf *p = pbuf_alloc(PBUF_RAW, (u16_t)len, PBUF_POOL);
    if (!p) return;
    if (pbuf_take(p, data, (u16_t)len) != ERR_OK) {
        pbuf_free(p);
        return;
    }
    /* input is tcpip_input: it posts the frame to the TCP/IP thread. */
    if (s_wlan_netif.input(p, &s_wlan_netif) != ERR_OK) pbuf_free(p);
}

static err_t wlan_netif_init(struct netif *nif)
{
    nif->name[0]    = 'w';
    nif->name[1]    = 'l';
    nif->output     = etharp_output;
    nif->linkoutput = wlan_linkoutput;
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

static void wlan_ext_cb(struct netif *nif, netif_nsc_reason_t reason,
                        const netif_ext_callback_args_t *args)
{
    (void)args;
    if (nif != &s_wlan_netif) return;
    if (!(reason & (LWIP_NSC_IPV4_ADDRESS_CHANGED | LWIP_NSC_IPV4_SETTINGS_CHANGED |
                    LWIP_NSC_STATUS_CHANGED | LWIP_NSC_LINK_CHANGED))) {
        return;
    }

    bool up = netif_is_up(nif) && netif_is_link_up(nif) &&
              !ip4_addr_isany_val(*netif_ip4_addr(nif));

    if (up) {
        ip4addr_ntoa_r(netif_ip4_addr(nif),    s_info.ip,      sizeof(s_info.ip));
        ip4addr_ntoa_r(netif_ip4_gw(nif),      s_info.gw,      sizeof(s_info.gw));
        ip4addr_ntoa_r(netif_ip4_netmask(nif), s_info.netmask, sizeof(s_info.netmask));
    } else {
        s_info.ip[0]      = '\0';
        s_info.gw[0]      = '\0';
        s_info.netmask[0] = '\0';
    }

    bool signal_ok = false;
    osal_critical_enter(&s_mux);
    s_have_ip = up;
    if (up && s_connecting && s_connect_result == WIFI_CONNECT_NONE) {
        s_connect_result = WIFI_CONNECT_OK;
        signal_ok = true;
    }
    osal_critical_exit(&s_mux);

    if (up) {
        /* Level-triggered: s_have_ip is the source of truth, the semaphore is
         * only the wakeup for wifi_netif_wait_ip() callers. */
        osal_sem_give(s_netif_sem);
        if (signal_ok) osal_sem_give(s_connect_sem);
    } else {
        /* IP is gone: drop any pending wake so a later waiter blocks. */
        osal_sem_take(s_netif_sem, 0);
    }
}

static void on_wifi_event(int event, void *ctx)
{
    (void)ctx;

    if (event == HAL_WIFI_EVENT_STA_CONNECTED) {
        /* The driver delivers frames to the station interface only once it is
         * associated, as esp_netif's glue did. Every association registers
         * again, which is harmless. */
        hal_wifi_set_rx_cb(wlan_rx_cb, NULL);
        netifapi_netif_set_link_up(&s_wlan_netif);
        netifapi_dhcp_start(&s_wlan_netif);
        return;
    }
    if (event != HAL_WIFI_EVENT_STA_DISCONNECTED) return;

    s_info.ssid[0] = '\0';
    s_info.rssi    = 0;

    bool signal_fail = false;
    osal_critical_enter(&s_mux);
    s_have_ip = false;
    if (s_connecting && s_connect_result == WIFI_CONNECT_NONE) {
        s_connect_result = WIFI_CONNECT_FAIL;
        signal_fail = true;
    }
    osal_critical_exit(&s_mux);

    /* release_and_stop zeroes the address, so the ext callback clears s_info;
     * a plain dhcp_stop would leave the dead lease on the interface. */
    netifapi_dhcp_release_and_stop(&s_wlan_netif);
    netifapi_netif_set_link_down(&s_wlan_netif);

    osal_sem_take(s_netif_sem, 0);
    if (signal_fail) osal_sem_give(s_connect_sem);
}

int wifi_netif_attach(const uint8_t mac[6])
{
    if (s_attached) return 0;

    if (!s_connect_sem) {
        s_connect_sem = osal_sem_create_binary();
        if (!s_connect_sem) return -ENOMEM;
    }
    if (!s_netif_sem) {
        s_netif_sem = osal_sem_create_binary();
        if (!s_netif_sem) return -ENOMEM;
    }

    memcpy(s_hwaddr, mac, sizeof(s_hwaddr));

    /* Registered before netif_add: lwIP walks this list only on a netif event,
     * and none can fire between tcpip_init and the add below. */
    netif_add_ext_callback(&s_ext_cb, wlan_ext_cb);

    if (netifapi_netif_add(&s_wlan_netif, IP4_ADDR_ANY4, IP4_ADDR_ANY4,
                           IP4_ADDR_ANY4, NULL, wlan_netif_init,
                           tcpip_input) != ERR_OK) {
        netif_remove_ext_callback(&s_ext_cb);
        klog_e(TAG, "netif_add failed");
        return -EIO;
    }
    netifapi_netif_set_default(&s_wlan_netif);
    netifapi_netif_set_up(&s_wlan_netif);

    hal_wifi_set_event_cb(on_wifi_event, NULL);
    s_attached = true;
    return 0;
}

duneos_net_info_t *wifi_netif_info(void)
{
    return &s_info;
}

bool wifi_netif_has_ip(void)
{
    osal_critical_enter(&s_mux);
    bool up = s_have_ip;
    osal_critical_exit(&s_mux);
    return up;
}

uint32_t wifi_netif_ipv4(void)
{
    return wifi_netif_has_ip() ? netif_ip4_addr(&s_wlan_netif)->addr : 0;
}

void wifi_netif_connect_begin(void)
{
    osal_critical_enter(&s_mux);
    s_connecting     = true;
    s_connect_result = WIFI_CONNECT_NONE;
    osal_critical_exit(&s_mux);
    osal_sem_take(s_connect_sem, 0);
}

void wifi_netif_connect_abort(void)
{
    osal_critical_enter(&s_mux);
    s_connecting = false;
    osal_critical_exit(&s_mux);
}

wifi_connect_result_t wifi_netif_connect_wait(uint32_t timeout_ms)
{
    uint32_t to = (timeout_ms == 0) ? OSAL_WAIT_FOREVER : timeout_ms;
    osal_sem_take(s_connect_sem, to);

    osal_critical_enter(&s_mux);
    s_connecting = false;
    wifi_connect_result_t result = s_connect_result;
    osal_critical_exit(&s_mux);
    return result;
}

int wifi_netif_wait_ip(uint32_t timeout_ms)
{
    /* Level-triggered: a plain binary semaphore is edge-triggered and would
     * hang a late waiter, so s_have_ip is the state and the semaphore only the
     * blocking wakeup. */
    if (wifi_netif_has_ip()) return 0;

    uint32_t to = (timeout_ms == 0) ? OSAL_WAIT_FOREVER : timeout_ms;
    if (osal_sem_take(s_netif_sem, to) != 0) return -1;

    if (wifi_netif_has_ip()) {
        /* Cascade the wake so every waiter that blocked before IP-up releases;
         * a leftover token is drained on the next disconnect. */
        osal_sem_give(s_netif_sem);
        return 0;
    }
    return -1;
}

void wifi_netif_down(void)
{
    /* esp_wifi_stop() does not always raise a disconnect event, and a lease
     * left on a dead link would have get_info() report a stale address. */
    netifapi_dhcp_release_and_stop(&s_wlan_netif);
    netifapi_netif_set_link_down(&s_wlan_netif);

    osal_critical_enter(&s_mux);
    s_have_ip = false;
    osal_critical_exit(&s_mux);
    osal_sem_take(s_netif_sem, 0);

    char mac[sizeof(s_info.mac)];
    memcpy(mac, s_info.mac, sizeof(mac));
    memset(&s_info, 0, sizeof(s_info));
    memcpy(s_info.mac, mac, sizeof(mac));
}
