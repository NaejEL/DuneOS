/*
 * ESP-IDF's DHCP server behind hal_lwip.h, one server per interface. The only
 * file that names dhcpserver: the netdev registry calls the hal_lwip_dhcps_* seam
 * and never sees these types.
 *
 * lwIP's core locking is off and dhcpserver makes raw lwIP calls (udp_new,
 * sys_timeout), so every entry runs on the TCP/IP thread. The request travels by
 * tcpip_callback() in a block this file owns, with a completion semaphore it
 * owns: tcpip_api_call() would put the request on the caller's stack and wait on
 * the caller's per-thread semaphore, and a caller the supervisor deletes while
 * it waits leaves the TCP/IP thread writing into a freed stack. The caller's wait
 * is bounded; the request slot is released by the TCP/IP side, never by the
 * caller, so a deleted caller cannot leave it taken.
 */
#include "duneos/hal_lwip.h"
#include "duneos/osal.h"

#include "dhcpserver/dhcpserver.h"
#include "dhcpserver/dhcpserver_options.h"
#include "lwip/ip4_addr.h"
#include "lwip/netif.h"
#include "lwip/tcpip.h"

#include <errno.h>
#include <stdbool.h>
#include <string.h>

#define DHCPS_MAX   4
#define RES_RING    4

enum { OP_START = 1, OP_STOP, OP_LEASE };

/* Touched on the TCP/IP thread only. */
static struct {
    struct netif *netif;
    dhcps_t      *srv;
} s_srv[DHCPS_MAX];

static struct {
    int           op;
    unsigned      seq;
    struct netif *netif;
    uint32_t      ip, netmask, first, last;
    unsigned      flags;
    uint8_t       mac[6];
} s_req;

/* Indexed by seq: the caller reads its answer after the slot may have been
 * released to the next request. */
static struct {
    int      rc;
    uint32_t leased;
} s_res[RES_RING];

static unsigned        s_seq;
static osal_sem_t      s_slot, s_done;
static osal_spinlock_t s_mux = OSAL_SPINLOCK_INIT;

static int sems_ready(void)
{
    osal_critical_enter(&s_mux);
    bool ok = s_slot && s_done;
    osal_critical_exit(&s_mux);
    if (ok) return 0;

    osal_sem_t slot = osal_sem_create_binary();
    osal_sem_t done = osal_sem_create_binary();
    if (!slot || !done) {
        if (slot) osal_sem_destroy(slot);
        if (done) osal_sem_destroy(done);
        return -ENOMEM;
    }
    bool mine = false;
    osal_critical_enter(&s_mux);
    if (!s_slot) {
        s_slot = slot;
        s_done = done;
        mine = true;
    }
    osal_critical_exit(&s_mux);
    if (mine) {
        osal_sem_give(slot);
    } else {
        osal_sem_destroy(slot);
        osal_sem_destroy(done);
    }
    return 0;
}

static int srv_index(const struct netif *nif)
{
    for (int i = 0; i < DHCPS_MAX; i++)
        if (s_srv[i].srv && s_srv[i].netif == nif) return i;
    return -1;
}

static int start_here(void)
{
    if (srv_index(s_req.netif) >= 0) return -EBUSY;
    int free_at = -1;
    for (int i = 0; i < DHCPS_MAX && free_at < 0; i++)
        if (!s_srv[i].srv) free_at = i;
    if (free_at < 0) return -ENOMEM;

    dhcps_t *s = dhcps_new();
    if (!s) return -ENOMEM;

    ip4_addr_t mask  = { .addr = s_req.netmask };
    dhcps_lease_t pool = {
        .enable   = true,
        .start_ip = { .addr = s_req.first },
        .end_ip   = { .addr = s_req.last },
    };
    dhcps_offer_t router = (s_req.flags & HAL_LWIP_DHCPS_ROUTER) ? OFFER_ROUTER : 0;
    dhcps_offer_t none   = 0;
    dhcps_set_option_info(s, SUBNET_MASK, &mask, sizeof(mask));
    dhcps_set_option_info(s, REQUESTED_IP_ADDRESS, &pool, sizeof(pool));
    dhcps_set_option_info(s, ROUTER_SOLICITATION_ADDRESS, &router, sizeof(router));
    dhcps_set_option_info(s, DOMAIN_NAME_SERVER, &none, sizeof(none));

    ip4_addr_t ip = { .addr = s_req.ip };
    if (dhcps_start(s, s_req.netif, ip) != ERR_OK) {
        dhcps_delete(s);
        return -EINVAL;
    }
    s_srv[free_at].netif = s_req.netif;
    s_srv[free_at].srv   = s;
    return 0;
}

static void on_tcpip(void *unused)
{
    (void)unused;
    int      rc     = 0;
    uint32_t leased = 0;

    switch (s_req.op) {
    case OP_START:
        rc = start_here();
        break;
    case OP_STOP: {
        int i = srv_index(s_req.netif);
        if (i >= 0) {
            dhcps_stop(s_srv[i].srv, s_req.netif);
            dhcps_delete(s_srv[i].srv);
            s_srv[i].srv   = NULL;
            s_srv[i].netif = NULL;
        }
        break;
    }
    case OP_LEASE: {
        int i = srv_index(s_req.netif);
        ip4_addr_t ip;
        if (i >= 0 && dhcp_search_ip_on_mac(s_srv[i].srv, s_req.mac, &ip))
            leased = ip.addr;
        else
            rc = -ENOENT;
        break;
    }
    default:
        rc = -EINVAL;
    }

    s_res[s_req.seq % RES_RING].rc     = rc;
    s_res[s_req.seq % RES_RING].leased = leased;
    osal_sem_give(s_done);
    osal_sem_give(s_slot);
}

static int call(int op, struct netif *nif, uint32_t ip, uint32_t mask,
                uint32_t first, uint32_t last, unsigned flags,
                const uint8_t *mac, uint32_t *leased)
{
    int rc = sems_ready();
    if (rc != 0) return rc;
    if (osal_sem_take(s_slot, HAL_LWIP_SLOT_WAIT_MS) != 0) return -EBUSY;

    unsigned seq = ++s_seq;
    s_req.op      = op;
    s_req.seq     = seq;
    s_req.netif   = nif;
    s_req.ip      = ip;
    s_req.netmask = mask;
    s_req.first   = first;
    s_req.last    = last;
    s_req.flags   = flags;
    if (mac) memcpy(s_req.mac, mac, sizeof(s_req.mac));

    osal_sem_take(s_done, 0);
    if (tcpip_callback(on_tcpip, NULL) != ERR_OK) {
        osal_sem_give(s_slot);
        return -ENOMEM;
    }
    if (osal_sem_take(s_done, HAL_LWIP_CALL_TIMEOUT_MS) != 0) return -ETIMEDOUT;

    rc = s_res[seq % RES_RING].rc;
    if (rc == 0 && leased) *leased = s_res[seq % RES_RING].leased;
    return rc;
}

int hal_lwip_dhcps_start(void *netif, uint32_t ip, uint32_t netmask,
                         uint32_t first_ip, uint32_t last_ip, unsigned flags)
{
    if (!netif) return -EINVAL;
    return call(OP_START, netif, ip, netmask, first_ip, last_ip, flags, NULL, NULL);
}

int hal_lwip_dhcps_stop(void *netif)
{
    if (!netif) return -EINVAL;
    return call(OP_STOP, netif, 0, 0, 0, 0, 0, NULL, NULL);
}

int hal_lwip_dhcps_lease(void *netif, const uint8_t mac[6], uint32_t *ip)
{
    if (!netif || !mac || !ip) return -EINVAL;
    return call(OP_LEASE, netif, 0, 0, 0, 0, 0, mac, ip);
}
