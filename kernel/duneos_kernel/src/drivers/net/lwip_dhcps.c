/*
 * The DHCP server (dhcp_server.h) behind hal_lwip.h, one per interface.
 *
 * lwIP's core locking is off and the server makes raw lwIP calls, so every entry
 * runs on the TCP/IP thread. The request travels by
 * tcpip_callback() in a block this file owns, with a completion semaphore it
 * owns: tcpip_api_call() would put the request on the caller's stack and wait on
 * the caller's per-thread semaphore, and a caller the supervisor deletes while
 * it waits leaves the TCP/IP thread writing into a freed stack. The caller's wait
 * is bounded; the request slot is released by the TCP/IP side once the request
 * is posted, and by hal_lwip_task_reap() when the caller was deleted between
 * claiming the slot and posting, so a deleted caller cannot leave it taken.
 */
#include "duneos/hal_lwip.h"
#include "duneos/osal.h"

#include "dhcp_server.h"

#include "lwip/ip4_addr.h"
#include "lwip/netif.h"
#include "lwip/tcpip.h"

#include <errno.h>
#include <stdbool.h>
#include <string.h>

#define DHCPS_MAX   4
#define RES_RING    4
#define DHCPS_WAIT_SLICE_MS 50

enum { OP_START = 1, OP_STOP, OP_LEASE };

/* Touched on the TCP/IP thread only. */
static struct {
    struct netif  *netif;
    dhcp_server_t *srv;
} s_srv[DHCPS_MAX];

typedef struct {
    int           op;
    unsigned      seq;
    struct netif *netif;
    uint32_t      ip, netmask, first, last;
    unsigned      flags;
    uint8_t       mac[6];
} request_t;

/* CLAIMED: a caller owns the block and has not posted it yet (the only state a
 * reap may release). POSTED: queued for the TCP/IP thread, which owns it. */
enum { RQ_IDLE, RQ_CLAIMED, RQ_POSTED, RQ_RUNNING };

static struct {
    request_t   r;
    int         state;
    const void *owner;
} s_req;

/* Indexed by seq: the caller reads its answer after the slot may have been
 * released to the next request. */
static struct {
    int      rc;
    uint32_t leased;
} s_res[RES_RING];

static unsigned        s_seq, s_done_seq;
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
    if (!mine) {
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

static int start_here(const request_t *q)
{
    if (srv_index(q->netif) >= 0) return -EEXIST;
    int free_at = -1;
    for (int i = 0; i < DHCPS_MAX && free_at < 0; i++)
        if (!s_srv[i].srv) free_at = i;
    if (free_at < 0) return -ENOMEM;

    dhcp_server_t *s = dhcp_server_start(q->netif, q->ip, q->netmask, q->first, q->last,
                                         q->flags & HAL_LWIP_DHCPS_ROUTER);
    if (!s) return -ENOMEM;
    s_srv[free_at].netif = q->netif;
    s_srv[free_at].srv   = s;
    return 0;
}

static void on_tcpip(void *unused)
{
    (void)unused;
    request_t q = { 0 };
    osal_critical_enter(&s_mux);
    const bool mine = s_req.state == RQ_CLAIMED || s_req.state == RQ_POSTED;
    if (mine) {
        s_req.state = RQ_RUNNING;
        q = s_req.r;
    }
    osal_critical_exit(&s_mux);
    if (!mine) return;

    int      rc     = 0;
    uint32_t leased = 0;

    switch (q.op) {
    case OP_START:
        rc = start_here(&q);
        break;
    case OP_STOP: {
        int i = srv_index(q.netif);
        if (i >= 0) {
            dhcp_server_stop(s_srv[i].srv);
            s_srv[i].srv   = NULL;
            s_srv[i].netif = NULL;
        }
        break;
    }
    case OP_LEASE: {
        int i = srv_index(q.netif);
        if (i < 0 || !dhcp_server_lease(s_srv[i].srv, q.mac, &leased)) rc = -ENOENT;
        break;
    }
    default:
        rc = -EINVAL;
    }

    s_res[q.seq % RES_RING].rc     = rc;
    s_res[q.seq % RES_RING].leased = leased;
    osal_critical_enter(&s_mux);
    s_done_seq  = q.seq;
    s_req.state = RQ_IDLE;
    osal_critical_exit(&s_mux);
    osal_sem_give(s_done);
    osal_sem_give(s_slot);
}

static bool claim(const request_t *q, unsigned *seq)
{
    const uint32_t start = osal_uptime_ms();
    for (;;) {
        bool got = false;
        osal_critical_enter(&s_mux);
        if (s_req.state == RQ_IDLE) {
            s_req.state = RQ_CLAIMED;
            s_req.owner = osal_task_current();
            s_req.r     = *q;
            s_req.r.seq = *seq = ++s_seq;
            got = true;
        }
        osal_critical_exit(&s_mux);
        if (got) return true;
        const uint32_t waited = osal_uptime_ms() - start;
        if (waited >= HAL_LWIP_SLOT_WAIT_MS) return false;
        uint32_t left = HAL_LWIP_SLOT_WAIT_MS - waited;
        osal_sem_take(s_slot, left < DHCPS_WAIT_SLICE_MS ? left : DHCPS_WAIT_SLICE_MS);
    }
}

int hal_lwip_task_reap(const void *task)
{
    osal_critical_enter(&s_mux);
    const bool mine = s_req.state == RQ_CLAIMED && s_req.owner == task;
    if (mine) s_req.state = RQ_IDLE;
    osal_critical_exit(&s_mux);
    if (mine) osal_sem_give(s_slot);
    return mine ? 1 : 0;
}

static int call(int op, struct netif *nif, uint32_t ip, uint32_t mask,
                uint32_t first, uint32_t last, unsigned flags,
                const uint8_t *mac, uint32_t *leased)
{
    int rc = sems_ready();
    if (rc != 0) return rc;

    request_t q = { .op = op, .netif = nif, .ip = ip, .netmask = mask,
                    .first = first, .last = last, .flags = flags };
    if (mac) memcpy(q.mac, mac, sizeof(q.mac));
    unsigned seq;
    if (!claim(&q, &seq)) return -EBUSY;

    if (tcpip_callback(on_tcpip, NULL) != ERR_OK) {
        osal_critical_enter(&s_mux);
        if (s_req.state == RQ_CLAIMED && s_req.r.seq == seq) s_req.state = RQ_IDLE;
        osal_critical_exit(&s_mux);
        osal_sem_give(s_slot);
        return -ENOMEM;
    }
    osal_critical_enter(&s_mux);
    if (s_req.state == RQ_CLAIMED && s_req.r.seq == seq) s_req.state = RQ_POSTED;
    osal_critical_exit(&s_mux);

    /* The completion is the sequence number, the semaphore only a wakeup hint: a
     * token another caller took costs one slice, not the wait. */
    const uint32_t start = osal_uptime_ms();
    for (;;) {
        osal_critical_enter(&s_mux);
        const bool finished = (int)(s_done_seq - seq) >= 0;
        osal_critical_exit(&s_mux);
        if (finished) break;
        const uint32_t waited = osal_uptime_ms() - start;
        if (waited >= HAL_LWIP_CALL_TIMEOUT_MS) return -ETIMEDOUT;
        uint32_t left = HAL_LWIP_CALL_TIMEOUT_MS - waited;
        osal_sem_take(s_done, left < DHCPS_WAIT_SLICE_MS ? left : DHCPS_WAIT_SLICE_MS);
    }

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
