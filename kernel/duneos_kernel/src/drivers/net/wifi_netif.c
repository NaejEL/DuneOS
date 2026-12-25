/*
 * WiFi STA link driver — see wifi_netif.h. It registers "wlan0" with the netdev
 * registry (netdev.h), which owns the lwIP interface, the DHCP client and the
 * default route; this file is the link (transmit, receive, carrier) and the
 * IP-up bookkeeping the connect call blocks on.
 *
 * Threads: the transmit and the ext callback run on lwIP's TCP/IP thread, the RX
 * callback on the WiFi driver's task, the hal event callback on the event task.
 */

#include "wifi_netif.h"

#include "duneos/hal_wifi.h"
#include "duneos/klog.h"
#include "duneos/netdev.h"
#include "duneos/osal.h"
#include "duneos/stop_wait.h"

#include "lwip/ip4_addr.h"
#include "lwip/netif.h"

#include <errno.h>
#include <string.h>

#define TAG "duneos/wifi"

static osal_spinlock_t       s_mux            = OSAL_SPINLOCK_INIT;
static bool                  s_connecting     = false;
static bool                  s_connect_assoc;   /* the pending attempt has associated */
#define CONNECT_LOOK_AGAIN 2
static uint8_t               s_connect_tries;
static wifi_connect_result_t s_connect_result = WIFI_CONNECT_NONE;
static bool                  s_have_ip        = false;   /* level-triggered IP flag */
static osal_sem_t            s_connect_sem    = NULL;    /* per-connect-attempt signal */
static osal_sem_t            s_netif_sem      = NULL;    /* wakes wifi_netif_wait_ip */
static duneos_net_info_t     s_info;

static int                   s_h = -1;

/* The TX path into the radio. The TCP/IP thread keeps handing frames down (an RST for a
 * socket an app left, a DHCP release, an ARP) for as long as the netif exists, and
 * esp_wifi_internal_tx() posts each one to a queue the radio owns: once esp_wifi_deinit() has
 * freed that queue the post is a send on a stale handle (xQueueGenericSend, the fault of a
 * stopped wpa_supplicant). The path is closed before the radio goes down and reopens on the next
 * association; a frame refused while it is closed is a dropped frame, as on a link that is down.
 * Declared next to s_attached so the three bytes share one word. */
static bool                  s_tx_closed;
static uint8_t               s_tx_busy;
static bool                  s_attached;
NETIF_DECLARE_EXT_CALLBACK(s_ext_cb)

/* The station's metric: a wired link (NET-CORE-02) sits below it and wins. */
#define WLAN_METRIC 600

#define FRAME_DRAIN_MS 180u

static int wlan_tx(void *ctx, const uint8_t *frame, size_t len)
{
    (void)ctx;
    osal_critical_enter(&s_mux);
    bool closed = s_tx_closed;
    if (!closed) s_tx_busy++;
    osal_critical_exit(&s_mux);
    if (closed) return -ENETDOWN;

    int rc = hal_wifi_tx_packet(frame, len);
    osal_critical_enter(&s_mux);
    s_tx_busy--;
    osal_critical_exit(&s_mux);
    return rc;
}

static void tx_set_closed(bool closed)
{
    osal_critical_enter(&s_mux);
    s_tx_closed = closed;
    osal_critical_exit(&s_mux);
}

/* Closes the path and waits, bounded, for a frame already inside the radio to come out. */
static void tx_close_and_drain(void)
{
    tx_set_closed(true);
    for (uint32_t waited = 0; waited < FRAME_DRAIN_MS; waited++) {
        osal_critical_enter(&s_mux);
        unsigned busy = s_tx_busy;   /* the TCP/IP thread is the only sender: a handful at most */
        osal_critical_exit(&s_mux);
        if (busy == 0) return;
        osal_delay_ms(1);
    }
    klog_w(TAG, "a frame did not leave the radio before it went down");
}

static void wlan_rx_cb(const uint8_t *data, size_t len, void *ctx)
{
    (void)ctx;
    netdev_rx(s_h, data, len);
}

static void wlan_ext_cb(struct netif *nif, netif_nsc_reason_t reason,
                        const netif_ext_callback_args_t *args)
{
    (void)args;
    if (s_h < 0 || nif != netdev_netif(s_h)) return;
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
        tx_set_closed(false);
        osal_critical_enter(&s_mux);
        s_connect_assoc = true;
        osal_critical_exit(&s_mux);
        netdev_set_carrier(s_h, true);
        return;
    }
    if (event != HAL_WIFI_EVENT_STA_DISCONNECTED && event != HAL_WIFI_EVENT_STA_LEFT &&
        event != HAL_WIFI_EVENT_STA_NOT_FOUND) return;

    s_info.ssid[0] = '\0';
    s_info.rssi    = 0;
    tx_set_closed(true);

    bool signal_fail = false, again = false;
    osal_critical_enter(&s_mux);
    s_have_ip = false;
    /* The first scan after the radio restarts can miss a network that is there (seen when
     * leaving a network and choosing it again at once): look again before giving up. */
    if (event == HAL_WIFI_EVENT_STA_NOT_FOUND && s_connecting && s_connect_tries > 0 &&
        s_connect_result == WIFI_CONNECT_NONE) {
        s_connect_tries--;
        again = true;
    }
    /* Our own leaving of the previous network says nothing about an attempt that has not
     * associated yet. */
    if (!again && s_connecting && s_connect_result == WIFI_CONNECT_NONE &&
        (event != HAL_WIFI_EVENT_STA_LEFT || s_connect_assoc)) {
        s_connect_result = WIFI_CONNECT_FAIL;
        signal_fail = true;
    }
    osal_critical_exit(&s_mux);

    /* Carrier loss releases the lease, which zeroes the address, so the ext
     * callback clears s_info. */
    netdev_set_carrier(s_h, false);

    osal_sem_take(s_netif_sem, 0);
    if (again && hal_wifi_connect_again() != 0) {
        osal_critical_enter(&s_mux);
        if (s_connecting && s_connect_result == WIFI_CONNECT_NONE) {
            s_connect_result = WIFI_CONNECT_FAIL;
            signal_fail = true;
        }
        osal_critical_exit(&s_mux);
    }
    if (signal_fail) osal_sem_give(s_connect_sem);
}

int wifi_netif_attach(const uint8_t mac[6])
{
    if (s_attached) {
        netdev_set_attached(s_h, true);
        return 0;
    }

    if (!s_connect_sem) {
        s_connect_sem = osal_sem_create_binary();
        if (!s_connect_sem) return -ENOMEM;
    }
    if (!s_netif_sem) {
        s_netif_sem = osal_sem_create_binary();
        if (!s_netif_sem) return -ENOMEM;
    }

    /* Registered before the interface exists: lwIP walks this list only on a
     * netif event, and none can fire before the registry adds it. */
    netif_add_ext_callback(&s_ext_cb, wlan_ext_cb);

    netdev_desc_t d = {
        .name   = "wlan0",
        .type   = NETDEV_WIFI_STA,
        .mtu    = 1500,
        .method = NETDEV_ADDR_DHCP,
        .metric = WLAN_METRIC,
        .tx     = wlan_tx,
    };
    memcpy(d.mac, mac, sizeof(d.mac));
    int h = netdev_register(&d);
    if (h < 0) {
        netif_remove_ext_callback(&s_ext_cb);
        klog_e(TAG, "netdev register: %d", h);
        return h == -ENOSPC || h == -EEXIST ? h : -EIO;
    }
    s_h = h;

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
    return wifi_netif_has_ip() ? netif_ip4_addr(netdev_netif(s_h))->addr : 0;
}

void wifi_netif_connect_begin(void)
{
    osal_critical_enter(&s_mux);
    s_connecting     = true;
    s_connect_assoc  = false;
    s_connect_tries  = CONNECT_LOOK_AGAIN;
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

void wifi_netif_connect_cancel(void)
{
    bool signal = false;
    osal_critical_enter(&s_mux);
    if (s_connecting && s_connect_result == WIFI_CONNECT_NONE) {
        s_connect_result = WIFI_CONNECT_CANCELED;
        signal = true;
    }
    osal_critical_exit(&s_mux);
    if (signal) osal_sem_give(s_connect_sem);
}

wifi_connect_result_t wifi_netif_connect_wait(uint32_t timeout_ms)
{
    uint32_t to = (timeout_ms == 0) ? OSAL_WAIT_FOREVER : timeout_ms;
    int taken = duneos_sem_take_stop_in_section(s_connect_sem, to);

    osal_critical_enter(&s_mux);
    s_connecting = false;
    wifi_connect_result_t result = s_connect_result;
    osal_critical_exit(&s_mux);
    return taken == -EINTR ? WIFI_CONNECT_STOPPED : result;
}

int wifi_netif_wait_ip(uint32_t timeout_ms)
{
    /* Level-triggered: a plain binary semaphore is edge-triggered and would
     * hang a late waiter, so s_have_ip is the state and the semaphore only the
     * blocking wakeup. */
    if (wifi_netif_has_ip()) return 0;

    uint32_t to = (timeout_ms == 0) ? OSAL_WAIT_FOREVER : timeout_ms;
    int taken = duneos_sem_take_stop(s_netif_sem, to);
    if (taken == -EINTR) {
        (void)duneos_supervisor_signal_point();
        errno = EINTR;
        return -1;
    }
    if (taken != 0) return -1;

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
    tx_close_and_drain();
    hal_wifi_set_rx_cb(NULL, NULL);
    /* esp_wifi_stop() does not always raise a disconnect event, and a lease
     * left on a dead link would have get_info() report a stale address. */
    netdev_set_carrier(s_h, false);

    osal_critical_enter(&s_mux);
    s_have_ip = false;
    osal_critical_exit(&s_mux);
    osal_sem_take(s_netif_sem, 0);

    char mac[sizeof(s_info.mac)];
    memcpy(mac, s_info.mac, sizeof(mac));
    memset(&s_info, 0, sizeof(s_info));
    memcpy(s_info.mac, mac, sizeof(mac));
}

void wifi_netif_detach(void)
{
    if (s_attached) netdev_set_attached(s_h, false);
}
