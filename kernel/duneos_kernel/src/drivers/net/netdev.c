/*
 * The network-interface registry — see duneos/netdev.h and ADR 079.
 *
 * Threads: every call into lwIP that changes an interface runs on the TCP/IP
 * thread, through netdev_call(); the registry's own state is guarded by one
 * spinlock held for a few instructions and never across a call into lwIP, klog
 * or the HAL. lwIP's core locking is off.
 */

#include "duneos/netdev.h"

#include "duneos/hal_lwip.h"
#include "duneos/klog.h"
#include "duneos/net_stack.h"
#include "duneos/osal.h"
#include "duneos/section.h"
#include "duneos/stop_wait.h"

#include "lwip/dhcp.h"
#include "lwip/etharp.h"
#include "lwip/ip4_addr.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/tcpip.h"

#include <errno.h>
#include <string.h>

#define TAG "duneos/netdev"

_Static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__,
               "the address arithmetic below reads lwIP's uint32_t as little-endian");

typedef struct {
    bool            used;
    bool            carrier;
    bool            present;       /* the lwIP netif is added */
    bool            ready;         /* netif_add has returned: nif.input is set */
    bool            dhcp_running;  /* lwIP's client is started on it */
    bool            foreign;       /* lwIP's own interface: listed, never managed */
    bool            pushing;       /* this layer is writing the netif's gateway */
    bool            admin_down;    /* SIOCSIFFLAGS cleared IFF_UP */
    bool            detached;      /* the link driver gave its radio back */
    uint8_t         rx_busy;       /* frames between the readiness check and the hand-off */
    netdev_type_t   type;
    netdev_method_t method;
    unsigned        flags;
    uint16_t        mtu;
    uint32_t        metric;
    uint32_t        ip, mask;      /* effective: the static configuration, or the lease */
    /* gw is what the stack routes through: the administrator's gateway when one is set,
     * else the lease's router on a DHCP interface, else none. */
    uint32_t        gw, adm_gw, lease_gw;
    struct {
        bool     enabled;          /* configured */
        bool     running;          /* the server is started on the netif */
        bool     router;
        uint32_t first, last;
    } srv;
    uint8_t         mac[6];
    char            name[NETDEV_NAME_MAX];
    int           (*tx)(void *ctx, const uint8_t *frame, size_t len);
    void           *ctx;
    int           (*admin)(void *ctx, bool up);
    void           *admin_ctx;
    struct duneos_if_stats st;
    struct netif    nif;
} slot_t;

static slot_t          s_tab[NETDEV_MAX];
static int             s_count;
static bool            s_up;
static bool            s_starting;    /* a caller is inside hal_lwip_start */
static bool            s_def_ours;
static osal_spinlock_t s_mux = OSAL_SPINLOCK_INIT;
NETIF_DECLARE_EXT_CALLBACK(s_ext_cb)

/* The one request slot: a block and two semaphores this layer owns. A request is
 * CLAIMED by a caller (it fills the block), POSTED to the TCP/IP thread, RUNNING
 * there, then IDLE again; the TCP/IP side releases it, never the caller, once it is
 * posted. A claim a deleted caller never posted is released by netdev_task_reap().
 * A completion is the sequence number s_done_seq reaching the request's own; s_done
 * and s_slot are only wakeup hints, so a token another caller took costs a slice,
 * not the wait. */
enum { RQ_IDLE, RQ_CLAIMED, RQ_POSTED, RQ_RUNNING };

static struct {
    void       (*fn)(void *arg);
    void        *arg;
    unsigned     seq;
    int          state;
    const void  *owner;
} s_req;
static unsigned   s_seq, s_done_seq;
static osal_sem_t s_slot, s_done, s_wait;

#define NETDEV_WAIT_SLICE_MS 50

static uint32_t ntoh32(uint32_t n) { return __builtin_bswap32(n); }

static bool on_link(uint32_t ip, uint32_t mask, uint32_t gw)
{
    return ip && mask && ((gw ^ ip) & mask) == 0;
}

/* Registry lock held. A gateway the address no longer contains goes with it, as
 * the kernel drops a route whose next hop is unreachable; `drop` is false only
 * where the caller has just set the gateway and the address is not its business.
 * An interface that is not transient and gets its address by DHCP is the exception
 * while it has none (carrier lost, lease released): the administrator's gateway
 * stays as a pending route, routes nothing, and is checked against the next lease. */
static void gw_refresh(slot_t *s, bool drop)
{
    const bool pending = s->method == NETDEV_ADDR_DHCP && !(s->flags & NETDEV_F_TRANSIENT) && !s->ip;
    if (drop && s->adm_gw && !pending && !on_link(s->ip, s->mask, s->adm_gw)) s->adm_gw = 0;
    if (drop && s->lease_gw && !on_link(s->ip, s->mask, s->lease_gw)) s->lease_gw = 0;
    s->gw = pending ? 0 : (s->adm_gw ? s->adm_gw : (s->method == NETDEV_ADDR_DHCP ? s->lease_gw : 0));
}

bool duneos_net_stack_up(void)
{
    osal_critical_enter(&s_mux);
    bool up = s_up;
    osal_critical_exit(&s_mux);
    return up;
}

/* ------------------------------------------------------------------ */
/* Requests to the TCP/IP thread                                       */
/* ------------------------------------------------------------------ */

static int sems_ready(void)
{
    osal_critical_enter(&s_mux);
    bool ok = s_slot && s_done && s_wait;
    osal_critical_exit(&s_mux);
    if (ok) return 0;

    osal_sem_t slot = osal_sem_create_binary();
    osal_sem_t done = osal_sem_create_binary();
    osal_sem_t wait = osal_sem_create_binary();
    if (!slot || !done || !wait) {
        if (slot) osal_sem_destroy(slot);
        if (done) osal_sem_destroy(done);
        if (wait) osal_sem_destroy(wait);
        return -ENOMEM;
    }

    bool mine = false;
    osal_critical_enter(&s_mux);
    if (!s_slot) {
        s_slot = slot;
        s_done = done;
        s_wait = wait;
        mine = true;
    }
    osal_critical_exit(&s_mux);
    if (!mine) {
        osal_sem_destroy(slot);
        osal_sem_destroy(done);
        osal_sem_destroy(wait);
    }
    return 0;
}

static void on_tcpip(void *unused)
{
    (void)unused;
    void (*fn)(void *) = NULL;
    void *arg          = NULL;
    unsigned seq       = 0;
    osal_critical_enter(&s_mux);
    if (s_req.state == RQ_CLAIMED || s_req.state == RQ_POSTED) {
        s_req.state = RQ_RUNNING;
        fn  = s_req.fn;
        arg = s_req.arg;
        seq = s_req.seq;
    }
    osal_critical_exit(&s_mux);
    if (!fn) return;

    fn(arg);
    osal_critical_enter(&s_mux);
    s_done_seq  = seq;
    s_req.state = RQ_IDLE;
    osal_critical_exit(&s_mux);
    osal_sem_give(s_done);
    osal_sem_give(s_slot);
}

static bool claim(void (*fn)(void *), void *arg, unsigned *seq)
{
    const uint32_t start = osal_uptime_ms();
    for (;;) {
        bool got = false;
        osal_critical_enter(&s_mux);
        if (s_req.state == RQ_IDLE) {
            s_req.state = RQ_CLAIMED;
            s_req.owner = osal_task_current();
            s_req.fn    = fn;
            s_req.arg   = arg;
            s_req.seq   = *seq = ++s_seq;
            got = true;
        }
        osal_critical_exit(&s_mux);
        if (got) return true;
        const uint32_t waited = osal_uptime_ms() - start;
        if (waited >= NETDEV_SLOT_WAIT_MS) return false;
        uint32_t left = NETDEV_SLOT_WAIT_MS - waited;
        osal_sem_take(s_slot, left < NETDEV_WAIT_SLICE_MS ? left : NETDEV_WAIT_SLICE_MS);
    }
}

int netdev_call(void (*fn)(void *arg), void *arg)
{
    int rc = sems_ready();
    if (rc != 0) return rc;
    unsigned seq;
    if (!claim(fn, arg, &seq)) return -EBUSY;

    if (tcpip_callback(on_tcpip, NULL) != ERR_OK) {
        osal_critical_enter(&s_mux);
        if (s_req.state == RQ_CLAIMED && s_req.seq == seq) s_req.state = RQ_IDLE;
        osal_critical_exit(&s_mux);
        osal_sem_give(s_slot);
        return -ENOMEM;
    }
    osal_critical_enter(&s_mux);
    if (s_req.state == RQ_CLAIMED && s_req.seq == seq) s_req.state = RQ_POSTED;
    osal_critical_exit(&s_mux);

    const uint32_t start = osal_uptime_ms();
    for (;;) {
        osal_critical_enter(&s_mux);
        const bool done = (int)(s_done_seq - seq) >= 0;
        osal_critical_exit(&s_mux);
        if (done) return 0;
        const uint32_t waited = osal_uptime_ms() - start;
        if (waited >= NETDEV_CALL_TIMEOUT_MS) return -ETIMEDOUT;
        uint32_t left = NETDEV_CALL_TIMEOUT_MS - waited;
        osal_sem_take(s_done, left < NETDEV_WAIT_SLICE_MS ? left : NETDEV_WAIT_SLICE_MS);
    }
}

int netdev_call_task_reap(const void *task)
{
    osal_critical_enter(&s_mux);
    const bool mine = s_req.state == RQ_CLAIMED && s_req.owner == task;
    if (mine) s_req.state = RQ_IDLE;
    osal_critical_exit(&s_mux);
    if (mine) osal_sem_give(s_slot);
    return mine ? 1 : 0;
}

/* ------------------------------------------------------------------ */
/* Default route                                                       */
/* ------------------------------------------------------------------ */

static int default_locked(uint32_t *gw)
{
    int best = -1;
    for (int i = 0; i < s_count; i++) {
        const slot_t *s = &s_tab[i];
        if (!s->carrier || !s->ip || !s->gw) continue;
        if (best < 0 || s->metric < s_tab[best].metric) best = i;
    }
    if (best >= 0 && gw) *gw = s_tab[best].gw;
    return best;
}

int netdev_default(uint32_t *gw)
{
    osal_critical_enter(&s_mux);
    int d = default_locked(gw);
    osal_critical_exit(&s_mux);
    return d >= 0 ? d : -ENOENT;
}

static slot_t *slot_of_netif(const struct netif *nif);

/* A default netif the stack got from somewhere else (an SDK component that adds its
 * own) that still has a link, an address and a gateway keeps the route. */
static bool foreign_default_usable(void)
{
    const struct netif *cur = netif_default;
    if (!cur || slot_of_netif(cur)) return false;
    return netif_is_up(cur) && netif_is_link_up(cur) &&
           !ip4_addr_isany_val(*netif_ip4_addr(cur)) && !ip4_addr_isany_val(*netif_ip4_gw(cur));
}

/* TCP/IP thread. The stack's default netif follows the registry. */
static void default_apply(void)
{
    int d = netdev_default(NULL);
    if (d >= 0) {
        if (!foreign_default_usable() && netif_default != &s_tab[d].nif) {
            netif_set_default(&s_tab[d].nif);
            osal_critical_enter(&s_mux);
            s_def_ours = true;
            osal_critical_exit(&s_mux);
        }
        if (s_wait) osal_sem_give(s_wait);
        return;
    }
    osal_critical_enter(&s_mux);
    bool ours = s_def_ours;
    s_def_ours = false;
    osal_critical_exit(&s_mux);
    if (ours) netif_set_default(NULL);
    if (s_wait) osal_sem_take(s_wait, 0);
}

int duneos_netif_wait_ip(uint32_t timeout_ms)
{
    osal_critical_enter(&s_mux);
    int n = s_count;
    osal_critical_exit(&s_mux);
    if (n == 0) return -1;
    if (netdev_default(NULL) >= 0) return 0;
    if (!s_wait) return -1;

    uint32_t to = timeout_ms == 0 ? OSAL_WAIT_FOREVER : timeout_ms;
    int taken = duneos_sem_take_stop(s_wait, to);
    if (taken == -EINTR) {
        (void)duneos_supervisor_signal_point();
        errno = EINTR;
        return -1;
    }
    if (taken != 0) return -1;
    if (netdev_default(NULL) >= 0) {
        /* Cascade the wake so every waiter that blocked before the route came up
         * releases; a leftover token is drained when the route goes. */
        osal_sem_give(s_wait);
        return 0;
    }
    return -1;
}

/* ------------------------------------------------------------------ */
/* lwIP side                                                           */
/* ------------------------------------------------------------------ */

static err_t netdev_linkoutput(struct netif *nif, struct pbuf *p)
{
    slot_t *s = nif->state;
    struct pbuf *flat = NULL;
    const uint8_t *data = p->payload;
    if (p->len != p->tot_len) {
        /* The link takes one contiguous span; lwIP normally hands one already
         * (LWIP_NETIF_TX_SINGLE_PBUF), a chain is the fallback. */
        flat = pbuf_clone(PBUF_RAW, PBUF_RAM, p);
        if (!flat) {
            __atomic_fetch_add(&s->st.tx_dropped, 1, __ATOMIC_RELAXED);
            return ERR_MEM;
        }
        data = flat->payload;
    }
    int rc = s->tx(s->ctx, data, p->tot_len);
    if (flat) pbuf_free(flat);
    if (rc != 0) {
        __atomic_fetch_add(&s->st.tx_errors, 1, __ATOMIC_RELAXED);
        return ERR_IF;
    }
    __atomic_fetch_add(&s->st.tx_packets, 1, __ATOMIC_RELAXED);
    __atomic_fetch_add(&s->st.tx_bytes, p->tot_len, __ATOMIC_RELAXED);
    return ERR_OK;
}

static err_t netdev_netif_init(struct netif *nif)
{
    slot_t *s = nif->state;
    nif->name[0]    = s->name[0];
    nif->name[1]    = s->name[1];
    nif->output     = etharp_output;
    nif->linkoutput = netdev_linkoutput;
    nif->mtu        = s->mtu;
    nif->hwaddr_len = sizeof(s->mac);
    memcpy(nif->hwaddr, s->mac, sizeof(s->mac));
    nif->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP |
                 NETIF_FLAG_ETHERNET | NETIF_FLAG_IGMP;
#if LWIP_NETIF_HOSTNAME
    nif->hostname = "duneos";
#endif
    return ERR_OK;
}

static slot_t *slot_of_netif(const struct netif *nif)
{
    const slot_t *s = nif->state;
    if (s < &s_tab[0] || s >= &s_tab[NETDEV_MAX]) return NULL;
    return (slot_t *)s;
}

/* TCP/IP thread. Waits, bounded, for the frames that passed netdev_rx's readiness
 * check to finish their hand-off, so the netif is not rewritten under them. The
 * wait is for a few instructions; the bound covers a caller stopped in between. */
static void rx_drain(slot_t *s)
{
    for (uint32_t waited = 0;; waited++) {
        osal_critical_enter(&s_mux);
        const bool idle = s->rx_busy == 0;
        osal_critical_exit(&s_mux);
        if (idle) return;
        if (waited >= NETDEV_FRAME_DRAIN_MS) {
            klog_w(TAG, "%s: a receive did not finish", s->name);
            return;
        }
        osal_delay_ms(1);
    }
}

/* TCP/IP thread: write the netif's gateway without this layer's own event
 * handler taking it for the lease's router. */
static void push_gw(slot_t *s, uint32_t gw)
{
    const ip4_addr_t g = { .addr = gw };
    osal_critical_enter(&s_mux);
    s->pushing = true;
    osal_critical_exit(&s_mux);
    netif_set_gw(&s->nif, &g);
    osal_critical_enter(&s_mux);
    s->pushing = false;
    osal_critical_exit(&s_mux);
}

/* TCP/IP thread: make the stack's interface match the registry's slot. */
static void reconcile(void *arg)
{
    slot_t *s = arg;

    osal_critical_enter(&s_mux);
    const bool carrier   = s->carrier;
    const bool transient = (s->flags & NETDEV_F_TRANSIENT) != 0;
    const bool held_down = s->admin_down || s->detached;
    bool present         = s->present;
    bool dhcp_run        = s->dhcp_running;
    const netdev_method_t m = s->method;
    const uint32_t ip = s->ip, mask = s->mask, gw = s->gw;
    osal_critical_exit(&s_mux);

    const bool want = (!transient || carrier) && !held_down;
    if (want && !present) {
        rx_drain(s);
        memset(&s->nif, 0, sizeof(s->nif));
        ip4_addr_t a = { .addr = ip }, n = { .addr = mask }, g = { .addr = gw };
        osal_critical_enter(&s_mux);
        s->present = true;
        osal_critical_exit(&s_mux);
        if (!netif_add(&s->nif, &a, &n, &g, s, netdev_netif_init, tcpip_input)) {
            osal_critical_enter(&s_mux);
            s->present = false;
            osal_critical_exit(&s_mux);
            klog_e(TAG, "netif_add failed: %s", s->name);
            return;
        }
        netif_set_up(&s->nif);
        osal_critical_enter(&s_mux);
        s->ready = true;
        osal_critical_exit(&s_mux);
        present = true;
    } else if (!want && present) {
        osal_critical_enter(&s_mux);
        s->ready = false;
        osal_critical_exit(&s_mux);
        rx_drain(s);
        if (dhcp_run) {
            dhcp_release_and_stop(&s->nif);
            osal_critical_enter(&s_mux);
            s->dhcp_running = false;
            osal_critical_exit(&s_mux);
        }
        /* The client's state hangs from the netif, which the next add clears: lwIP frees it nowhere else. */
        dhcp_cleanup(&s->nif);
        netif_set_link_down(&s->nif);
        osal_critical_enter(&s_mux);
        s->present = false;
        osal_critical_exit(&s_mux);
        netif_remove(&s->nif);
        present = false;
    }

    if (present) {
        const ip4_addr_t a = { .addr = ip }, n = { .addr = mask }, g = { .addr = gw };
        /* A static address left from before the switch would stay on the stack until
         * a lease binds, while the registry reports none: gone at once, carrier or not. */
        if (m == NETDEV_ADDR_DHCP && !dhcp_run && netif_ip4_addr(&s->nif)->addr != 0) {
            const ip4_addr_t z = { .addr = 0 };
            netif_set_addr(&s->nif, &z, &z, &z);
        }
        if (carrier) {
            if (!netif_is_link_up(&s->nif)) netif_set_link_up(&s->nif);
            if (m == NETDEV_ADDR_DHCP) {
                if (!dhcp_run) {
                    dhcp_start(&s->nif);
                    osal_critical_enter(&s_mux);
                    s->dhcp_running = true;
                    osal_critical_exit(&s_mux);
                }
                if (ip && netif_ip4_gw(&s->nif)->addr != gw) push_gw(s, gw);
            }
        } else if (dhcp_run) {
            dhcp_release_and_stop(&s->nif);
            osal_critical_enter(&s_mux);
            s->dhcp_running = false;
            osal_critical_exit(&s_mux);
        }
        if (m != NETDEV_ADDR_DHCP) {
            if (dhcp_run && carrier) {
                dhcp_release_and_stop(&s->nif);
                osal_critical_enter(&s_mux);
                s->dhcp_running = false;
                osal_critical_exit(&s_mux);
            }
            if (netif_ip4_addr(&s->nif)->addr != ip || netif_ip4_netmask(&s->nif)->addr != mask ||
                netif_ip4_gw(&s->nif)->addr != gw)
                netif_set_addr(&s->nif, &a, &n, &g);
        }
        if (!carrier && netif_is_link_up(&s->nif)) netif_set_link_down(&s->nif);
    }
    default_apply();
}

static void netdev_ext_cb(struct netif *nif, netif_nsc_reason_t reason,
                          const netif_ext_callback_args_t *args)
{
    (void)args;
    slot_t *s = slot_of_netif(nif);
    if (!s) return;
    if (!(reason & (LWIP_NSC_IPV4_ADDRESS_CHANGED | LWIP_NSC_IPV4_SETTINGS_CHANGED))) return;

    bool changed = false, push = false;
    uint32_t want = 0;
    osal_critical_enter(&s_mux);
    if (s->present && s->method == NETDEV_ADDR_DHCP) {
        const uint32_t new_ip = netif_ip4_addr(nif)->addr;
        const bool moved = new_ip != s->ip;
        s->ip   = new_ip;
        s->mask = netif_ip4_netmask(nif)->addr;
        /* A new address is a new lease, whose router is what the netif holds even when it equals the
         * administrator's; a netmask-only change leaves the gateway this layer pushed in the netif. */
        if (!s->pushing && (moved || !(s->adm_gw && netif_ip4_gw(nif)->addr == s->adm_gw)))
            s->lease_gw = netif_ip4_gw(nif)->addr;
        /* lwIP's netif_set_addr (core/netif.c) raises one event carrying ADDRESS, NETMASK and GATEWAY
         * bits plus SETTINGS_CHANGED after all three are written, so address and netmask are read
         * together here; a lone netif_set_netmask raises NETMASK_CHANGED only and is filtered out above.
         * The gateway write this layer makes itself (netif_set_gw) raises GATEWAY_CHANGED only, so it
         * never reaches this point. */
        gw_refresh(s, !s->pushing);
        want    = s->gw;
        push    = !s->pushing && netif_ip4_gw(nif)->addr != want;
        changed = true;
    }
    osal_critical_exit(&s_mux);
    /* The lease writes its router into the netif; an administrator's gateway is put back. */
    if (push) push_gw(s, want);
    if (changed) default_apply();
}

/* ------------------------------------------------------------------ */
/* Registration                                                        */
/* ------------------------------------------------------------------ */

static slot_t *slot_at(int h)
{
    if (h < 0 || h >= NETDEV_MAX) return NULL;
    osal_critical_enter(&s_mux);
    bool used = s_tab[h].used;
    osal_critical_exit(&s_mux);
    return used ? &s_tab[h] : NULL;
}

static int netdev_stack_start_impl(void)
{
    /* One caller starts the stack; a concurrent one waits for its outcome and, when it
     * failed, becomes the next starter. */
    for (;;) {
        bool up, mine = false;
        osal_critical_enter(&s_mux);
        up = s_up;
        if (!up && !s_starting) {
            s_starting = true;
            mine       = true;
        }
        osal_critical_exit(&s_mux);
        if (up) return 0;
        if (mine) break;
        osal_delay_ms(1);
    }

    int rc = hal_lwip_start();
    /* Registered before any netif is added: lwIP walks this list only on a netif
     * event, and none can fire before the first add. */
    if (rc == 0) {
        netif_add_ext_callback(&s_ext_cb, netdev_ext_cb);
        (void)netdev_loopback_register();
    }
    osal_critical_enter(&s_mux);
    s_starting = false;
    if (rc == 0) s_up = true;
    osal_critical_exit(&s_mux);
    return rc;
}

/* A task deleted in the middle would leave s_starting set, and every later start would wait
 * for it for ever. */
int netdev_stack_start(void)
{
    return DUNEOS_SECTION(netdev_stack_start_impl());
}

int netdev_loopback_register(void)
{
    struct netif *lo = netif_find("lo0");
    if (!lo) return -ENODEV;

    int h;
    osal_critical_enter(&s_mux);
    h = s_count;
    for (int i = 0; i < s_count; i++)
        if (s_tab[i].foreign) h = -EEXIST;
    if (h == NETDEV_MAX) h = -ENOSPC;
    if (h >= 0) {
        slot_t *s = &s_tab[h];
        memset(s, 0, offsetof(slot_t, nif));
        s->used    = true;
        s->foreign = true;
        s->present = true;
        s->carrier = true;
        s->type    = NETDEV_LOOPBACK;
        s->method  = NETDEV_ADDR_STATIC;
        s->mtu     = lo->mtu ? lo->mtu : UINT16_MAX;   /* lwIP leaves it unset */
        s->ip      = netif_ip4_addr(lo)->addr;
        s->mask    = netif_ip4_netmask(lo)->addr;
        memcpy(s->name, "lo", 3);
        s_count++;
    }
    osal_critical_exit(&s_mux);
    return h;
}

/*
 * Applies the slot to the stack and to its DHCP server. The server is not part of
 * the TCP/IP-thread step (its own calls wait for that thread), so another task can
 * change the carrier between the step and the server's start: the pass repeats
 * until the server runs exactly when the link has carrier and one is configured.
 */
static int apply(slot_t *s)
{
    for (int pass = 0; pass < 4; pass++) {
        osal_critical_enter(&s_mux);
        bool want_srv    = s->carrier && s->srv.enabled;
        bool srv_running = s->srv.running;
        osal_critical_exit(&s_mux);

        if (!want_srv && srv_running) {
            int rc = hal_lwip_dhcps_stop(&s->nif);
            if (rc != 0) klog_w(TAG, "%s: dhcp server stop: %d", s->name, rc);
            osal_critical_enter(&s_mux);
            s->srv.running = false;
            osal_critical_exit(&s_mux);
        }

        int rc = netdev_call(reconcile, s);
        if (rc != 0) return rc;

        osal_critical_enter(&s_mux);
        want_srv    = s->carrier && s->srv.enabled;
        srv_running = s->srv.running;
        const uint32_t ip = s->ip, mask = s->mask, first = s->srv.first, last = s->srv.last;
        const bool router = s->srv.router;
        osal_critical_exit(&s_mux);

        if (want_srv && !srv_running) {
            rc = hal_lwip_dhcps_start(&s->nif, ip, mask, first, last,
                                      router ? HAL_LWIP_DHCPS_ROUTER : 0);
            /* A timed-out start is an abandoned request that still runs on the
             * TCP/IP thread and starts the server: the registry assumes it did, so
             * a stop (idempotent in the seam) reaches it. -EEXIST: it already runs. */
            const bool started = rc == 0 || rc == -EEXIST || rc == -ETIMEDOUT;
            if (!started) {
                klog_w(TAG, "%s: dhcp server start: %d", s->name, rc);
                return rc;
            }
            osal_critical_enter(&s_mux);
            s->srv.running = true;
            osal_critical_exit(&s_mux);
            if (rc == -ETIMEDOUT) return rc;
        }

        osal_critical_enter(&s_mux);
        const bool settled = (s->carrier && s->srv.enabled) == s->srv.running;
        osal_critical_exit(&s_mux);
        if (settled) return 0;
    }
    return 0;
}

int netdev_register(const netdev_desc_t *d)
{
    if (!d || !d->name || !d->tx) return -EINVAL;
    size_t n = strnlen(d->name, NETDEV_NAME_MAX);
    if (n == 0 || n >= NETDEV_NAME_MAX) return -EINVAL;

    int h;
    osal_critical_enter(&s_mux);
    h = s_count;
    for (int i = 0; i < s_count; i++) {
        if (strcmp(s_tab[i].name, d->name) == 0) {
            h = -EEXIST;
            break;
        }
    }
    if (h == NETDEV_MAX) h = -ENOSPC;
    if (h >= 0) {
        slot_t *s = &s_tab[h];
        memset(s, 0, offsetof(slot_t, nif));
        s->used   = true;
        s->type   = d->type;
        s->flags  = d->flags;
        s->mtu    = d->mtu ? d->mtu : 1500;
        s->metric = d->metric;
        s->method = d->method;
        s->tx     = d->tx;
        s->ctx    = d->ctx;
        memcpy(s->mac, d->mac, sizeof(s->mac));
        memcpy(s->name, d->name, n);
        s_count++;
    }
    osal_critical_exit(&s_mux);
    if (h < 0) return h;

    if (!(d->flags & NETDEV_F_TRANSIENT)) {
        int rc = apply(&s_tab[h]);
        if (rc != 0) klog_w(TAG, "%s: first apply: %d", d->name, rc);
    }
    return h;
}

static inline __attribute__((always_inline)) int rx_parts(int h, const uint8_t *frame, size_t head_len,
                                                          const uint8_t *tail, size_t tail_len, pbuf_type type)
{
    const size_t len = head_len + tail_len;
    slot_t *s = slot_at(h);
    if (!s) return -ENODEV;
    if (s->foreign) return -EOPNOTSUPP;
    if (!frame || len == 0 || len > UINT16_MAX) {
        __atomic_fetch_add(&s->st.rx_errors, 1, __ATOMIC_RELAXED);
        return -EINVAL;
    }
    /* The frame is in flight from here to the hand-off: the removal of a transient
     * interface waits for it (rx_drain), and the hand-off checks again, so a frame
     * never goes to an interface that left in between. */
    osal_critical_enter(&s_mux);
    const bool ready = s->ready && s->rx_busy < UINT8_MAX;
    if (ready) s->rx_busy++;
    osal_critical_exit(&s_mux);
    if (!ready) {
        __atomic_fetch_add(&s->st.rx_dropped, 1, __ATOMIC_RELAXED);
        return -ENETDOWN;
    }

    int rc = 0;
    struct pbuf *p = pbuf_alloc(PBUF_RAW, (u16_t)len, type);
    if (!p) {
        rc = -ENOMEM;
    } else if (pbuf_take(p, frame, (u16_t)head_len) != ERR_OK ||
               (tail_len && pbuf_take_at(p, tail, (u16_t)tail_len, (u16_t)head_len) != ERR_OK)) {
        pbuf_free(p);
        p  = NULL;
        rc = -ENOMEM;
    }

    if (rc == 0) {
        osal_critical_enter(&s_mux);
        const bool still = s->ready;
        osal_critical_exit(&s_mux);
        if (!still) {
            pbuf_free(p);
            p  = NULL;
            rc = -ENETDOWN;
        }
    }

    if (rc == 0) {
        __atomic_fetch_add(&s->st.rx_packets, 1, __ATOMIC_RELAXED);
        __atomic_fetch_add(&s->st.rx_bytes, (uint32_t)len, __ATOMIC_RELAXED);
        /* tcpip_input posts the frame to the TCP/IP thread. */
        if (tcpip_input(p, &s->nif) != ERR_OK) {
            pbuf_free(p);
            __atomic_fetch_add(&s->st.rx_errors, 1, __ATOMIC_RELAXED);
            rc = -EIO;
        }
    } else {
        __atomic_fetch_add(&s->st.rx_dropped, 1, __ATOMIC_RELAXED);
    }

    osal_critical_enter(&s_mux);
    s->rx_busy--;
    osal_critical_exit(&s_mux);
    return rc;
}

int netdev_rx(int h, const uint8_t *frame, size_t len)
{
    return rx_parts(h, frame, len, NULL, 0, PBUF_POOL);
}

int netdev_rx_split(int h, const uint8_t *head, size_t head_len, const uint8_t *tail, size_t tail_len)
{
    return rx_parts(h, head, head_len, tail, tail_len, PBUF_RAM);
}

void netdev_rx_lost(int h, uint32_t n)
{
    slot_t *s = slot_at(h);
    if (s && !s->foreign) __atomic_fetch_add(&s->st.rx_dropped, n, __ATOMIC_RELAXED);
}

int netdev_set_carrier(int h, bool up)
{
    slot_t *s = slot_at(h);
    if (!s) return -ENODEV;
    if (s->foreign) return -EOPNOTSUPP;
    osal_critical_enter(&s_mux);
    s->carrier = up;
    osal_critical_exit(&s_mux);
    return apply(s);
}

int netdev_set_admin_hook(int h, int (*cb)(void *ctx, bool up), void *ctx)
{
    slot_t *s = slot_at(h);
    if (!s) return -ENODEV;
    osal_critical_enter(&s_mux);
    s->admin     = cb;
    s->admin_ctx = ctx;
    osal_critical_exit(&s_mux);
    return 0;
}

int netdev_set_admin(int h, bool up)
{
    slot_t *s = slot_at(h);
    if (!s) return -ENODEV;
    if (s->foreign) return -EPERM;

    osal_critical_enter(&s_mux);
    int (*hook)(void *, bool) = s->admin;
    void *hctx = s->admin_ctx;
    osal_critical_exit(&s_mux);
    if (!hook) return -EOPNOTSUPP;

    int rc = hook(hctx, up);
    if (rc != 0) return rc;

    osal_critical_enter(&s_mux);
    s->admin_down = !up;
    osal_critical_exit(&s_mux);
    return apply(s);
}

int netdev_set_attached(int h, bool attached)
{
    slot_t *s = slot_at(h);
    if (!s) return -ENODEV;
    if (s->foreign) return -EOPNOTSUPP;
    osal_critical_enter(&s_mux);
    s->detached = !attached;
    osal_critical_exit(&s_mux);
    return apply(s);
}

struct netif *netdev_netif(int h)
{
    slot_t *s = slot_at(h);
    return s ? &s->nif : NULL;
}

/* ------------------------------------------------------------------ */
/* Queries                                                             */
/* ------------------------------------------------------------------ */

int netdev_count(void)
{
    osal_critical_enter(&s_mux);
    int n = s_count;
    osal_critical_exit(&s_mux);
    return n;
}

int netdev_find(const char *name)
{
    if (!name) return -ENODEV;
    int found = -ENODEV;
    osal_critical_enter(&s_mux);
    for (int i = 0; i < s_count; i++) {
        if (strncmp(s_tab[i].name, name, NETDEV_NAME_MAX) == 0) {
            found = i;
            break;
        }
    }
    osal_critical_exit(&s_mux);
    return found;
}

int netdev_by_index(int index)
{
    osal_critical_enter(&s_mux);
    bool ok = index >= 1 && index <= s_count;
    osal_critical_exit(&s_mux);
    return ok ? index - 1 : -ENODEV;
}

int netdev_info(int h, netdev_info_t *out)
{
    slot_t *s = slot_at(h);
    if (!s || !out) return -ENODEV;
    memset(out, 0, sizeof(*out));

    osal_critical_enter(&s_mux);
    memcpy(out->name, s->name, sizeof(out->name));
    out->type    = s->type;
    out->index   = h + 1;
    out->mtu     = s->mtu;
    out->ip      = s->ip;
    out->mask    = s->mask;
    out->gw      = s->gw;
    out->gw_admin = s->adm_gw;
    out->metric  = s->metric;
    out->method  = s->method;
    out->carrier = s->carrier;
    out->dhcps   = s->srv.enabled;
    memcpy(out->mac, s->mac, sizeof(out->mac));

    unsigned f = 0;
    if (s->present) f |= DUNEOS_IFF_UP;
    if (s->admin_down) f |= DUNEOS_IFF_ADMIN_DOWN;
    if (s->carrier) f |= DUNEOS_IFF_RUNNING;
    if (s->type == NETDEV_LOOPBACK)
        f |= DUNEOS_IFF_LOOPBACK;
    else
        f |= DUNEOS_IFF_BROADCAST | DUNEOS_IFF_MULTICAST;
    out->flags = f;
    osal_critical_exit(&s_mux);

    out->stats.rx_packets = __atomic_load_n(&s->st.rx_packets, __ATOMIC_RELAXED);
    out->stats.tx_packets = __atomic_load_n(&s->st.tx_packets, __ATOMIC_RELAXED);
    out->stats.rx_bytes   = __atomic_load_n(&s->st.rx_bytes, __ATOMIC_RELAXED);
    out->stats.tx_bytes   = __atomic_load_n(&s->st.tx_bytes, __ATOMIC_RELAXED);
    out->stats.rx_errors  = __atomic_load_n(&s->st.rx_errors, __ATOMIC_RELAXED);
    out->stats.tx_errors  = __atomic_load_n(&s->st.tx_errors, __ATOMIC_RELAXED);
    out->stats.rx_dropped = __atomic_load_n(&s->st.rx_dropped, __ATOMIC_RELAXED);
    out->stats.tx_dropped = __atomic_load_n(&s->st.tx_dropped, __ATOMIC_RELAXED);
    return 0;
}

/* ------------------------------------------------------------------ */
/* Configuration                                                       */
/* ------------------------------------------------------------------ */

static bool mask_is_prefix(uint32_t mask)
{
    uint32_t m = ntoh32(mask);
    return (~m & (~m + 1u)) == 0;
}

/* Two subnets overlap when their addresses agree under the shorter prefix. */
static bool overlaps(uint32_t ip, uint32_t mask, uint32_t oip, uint32_t omask)
{
    uint32_t m = mask & omask;
    return (ip & m) == (oip & m);
}

int netdev_set_addr(int h, uint32_t ip, uint32_t mask)
{
    slot_t *s = slot_at(h);
    if (!s) return -ENODEV;
    if (s->foreign) return -EOPNOTSUPP;
    if (ip != 0 && (mask == 0 || !mask_is_prefix(mask))) return -EINVAL;

    int rc = 0;
    osal_critical_enter(&s_mux);
    if (s->srv.enabled) {
        rc = -EBUSY;
    } else if (ip != 0) {
        for (int i = 0; i < s_count; i++) {
            if (&s_tab[i] == s || !s_tab[i].ip) continue;
            if (overlaps(ip, mask, s_tab[i].ip, s_tab[i].mask)) {
                rc = -EADDRINUSE;
                break;
            }
        }
    }
    if (rc == 0) {
        /* A lease's router is not the new static address's: only a gateway the
         * administrator set (or pinned by leaving DHCP) can carry over. */
        if (s->method == NETDEV_ADDR_DHCP && !s->adm_gw) s->adm_gw = s->gw;
        s->ip     = ip;
        s->mask   = ip ? mask : 0;
        s->method = ip ? NETDEV_ADDR_STATIC : NETDEV_ADDR_NONE;
        s->lease_gw = 0;
        gw_refresh(s, true);
    }
    osal_critical_exit(&s_mux);
    return rc != 0 ? rc : apply(s);
}

int netdev_set_gateway(int h, uint32_t gw)
{
    slot_t *s = slot_at(h);
    if (!s) return -ENODEV;
    if (s->foreign) return -EOPNOTSUPP;
    osal_critical_enter(&s_mux);
    s->adm_gw = gw;
    gw_refresh(s, false);
    osal_critical_exit(&s_mux);
    return apply(s);
}

int netdev_set_metric(int h, uint32_t metric)
{
    slot_t *s = slot_at(h);
    if (!s) return -ENODEV;
    if (s->foreign) return -EOPNOTSUPP;
    osal_critical_enter(&s_mux);
    s->metric = metric;
    osal_critical_exit(&s_mux);
    return apply(s);
}

int netdev_set_method(int h, netdev_method_t m)
{
    slot_t *s = slot_at(h);
    if (!s) return -ENODEV;
    if (s->foreign) return -EOPNOTSUPP;
    if (m != NETDEV_ADDR_NONE && m != NETDEV_ADDR_DHCP && m != NETDEV_ADDR_STATIC) return -EINVAL;

    int rc = 0;
    osal_critical_enter(&s_mux);
    if (s->srv.enabled && m != NETDEV_ADDR_STATIC) {
        rc = -EBUSY;
    } else if (m == NETDEV_ADDR_STATIC && !s->ip) {
        rc = -EINVAL;
    } else {
        /* A repeated DHCP request must keep the live lease: lwIP reports only changes. */
        if (m != NETDEV_ADDR_STATIC && m != s->method) {
            s->ip = s->mask = 0;
            s->lease_gw = 0;
            s->adm_gw   = 0;
        } else if (m == NETDEV_ADDR_STATIC && s->method == NETDEV_ADDR_DHCP && !s->adm_gw) {
            s->adm_gw = s->gw;
        }
        s->method = m;
        if (m == NETDEV_ADDR_STATIC) s->lease_gw = 0;
        gw_refresh(s, false);
    }
    osal_critical_exit(&s_mux);
    return rc != 0 ? rc : apply(s);
}

static bool pool_ok(uint32_t ip, uint32_t mask, uint32_t first, uint32_t last)
{
    if (!ip || !mask) return false;
    const uint32_t i = ntoh32(ip), m = ntoh32(mask), f = ntoh32(first), l = ntoh32(last);
    const uint32_t net = i & m, bcast = net | ~m;
    if (f > l) return false;
    if ((f & m) != net || (l & m) != net) return false;
    if (i >= f && i <= l) return false;
    if (net >= f && net <= l) return false;
    if (bcast >= f && bcast <= l) return false;
    return true;
}

int netdev_dhcps_start(int h, uint32_t first, uint32_t last, bool router)
{
    slot_t *s = slot_at(h);
    if (!s) return -ENODEV;
    if (s->foreign) return -EOPNOTSUPP;

    int rc = 0;
    osal_critical_enter(&s_mux);
    if (s->srv.enabled) {
        rc = -EBUSY;
    } else if (!pool_ok(s->ip, s->mask, first, last)) {
        rc = -EINVAL;
    } else {
        s->srv.enabled = true;
        s->srv.router  = router;
        s->srv.first   = first;
        s->srv.last    = last;
    }
    osal_critical_exit(&s_mux);
    if (rc != 0) return rc;

    rc = apply(s);
    if (rc != 0 && rc != -ETIMEDOUT) {
        osal_critical_enter(&s_mux);
        s->srv.enabled = false;
        osal_critical_exit(&s_mux);
    }
    return rc;
}

int netdev_dhcps_stop(int h)
{
    slot_t *s = slot_at(h);
    if (!s) return -ENODEV;
    if (s->foreign) return -EOPNOTSUPP;
    osal_critical_enter(&s_mux);
    s->srv.enabled = false;
    osal_critical_exit(&s_mux);
    return apply(s);
}

int netdev_dhcps_lease(int h, const uint8_t mac[6], uint32_t *ip)
{
    slot_t *s = slot_at(h);
    if (!s) return -ENODEV;
    if (!mac || !ip) return -EINVAL;
    osal_critical_enter(&s_mux);
    bool running = s->srv.running;
    osal_critical_exit(&s_mux);
    if (!running) return -ENOENT;
    return hal_lwip_dhcps_lease(&s->nif, mac, ip);
}
