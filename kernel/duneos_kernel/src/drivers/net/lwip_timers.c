/*
 * lwIP's timers (LWIP_TIMERS_CUSTOM). lwIP keeps some of its periodic ones at ten ticks a second
 * whether they have work or not. Here a periodic timer counts only while it has some: what is asked
 * is read each time the TCP/IP thread is about to sleep, so whatever starts the work starts the timer.
 *
 * Two of lwIP's choices for DHCP are corrected on the way, both on public fields.
 */

#include "lwip/opt.h"
#include "lwip/acd.h"
#include "lwip/dhcp.h"
#include "lwip/igmp.h"
#include "lwip/mem.h"
#include "lwip/priv/tcp_priv.h"
#include "lwip/prot/dhcp.h"
#include "lwip/sys.h"
#include "lwip/timeouts.h"
#include "lwip_port.h"

#define PERIODIC_MAX  8

typedef struct {
    bool  on;
    u32_t due;
} periodic_t;

static periodic_t        s_periodic[PERIODIC_MAX];     /* beside lwip_cyclic_timers[] */
static struct sys_timeo *s_once;                       /* by due time */

static bool before(u32_t a, u32_t b)
{
    return (s32_t)(a - b) < 0;
}

/* --- which periodic timer has work --------------------------------------------------------- */

/* lwIP waits 2 s before it repeats a lost request, whatever DHCP_REQUEST_BACKOFF_SEQUENCE says. */
static void request_wait_shortened(struct dhcp *d)
{
    const dhcp_timeout_t wait =
        (DHCP_REQUEST_BACKOFF_SEQUENCE(d->tries) + DHCP_FINE_TIMER_MSECS - 1) / DHCP_FINE_TIMER_MSECS;
    if (d->state == DHCP_STATE_REQUESTING && d->request_timeout > wait) d->request_timeout = wait;
}

static bool dhcp_waits(void)
{
    struct netif *netif;
    bool waits = false;
    NETIF_FOREACH(netif) {
        struct dhcp *d = netif_dhcp_data(netif);
        if (!d || !d->request_timeout) continue;
        request_wait_shortened(d);
        waits = true;
    }
    return waits;
}

static void dhcp_tick(void)
{
    struct netif *netif;
    dhcp_fine_tmr();
    /* Nobody answered the call to any server near the end of the lease: again, until it ends. */
    NETIF_FOREACH(netif) {
        struct dhcp *d = netif_dhcp_data(netif);
        if (d && d->state == DHCP_STATE_REBINDING && !d->request_timeout) d->t2_rebind_time = 1;
    }
}

static bool groups_wait(void)
{
    struct netif *netif;
    NETIF_FOREACH(netif)
        for (struct igmp_group *g = netif_igmp_data(netif); g; g = g->next)
            if (g->timer) return true;
    return false;
}

static bool has_work(lwip_cyclic_timer_handler tmr)
{
    if (tmr == tcp_tmr)       return tcp_active_pcbs || tcp_tw_pcbs;
    if (tmr == dhcp_fine_tmr) return dhcp_waits();
    if (tmr == acd_tmr)       return lwip_acd_busy();
    if (tmr == igmp_tmr)      return groups_wait();
    return true;        /* one a second: the ARP table, the leases, the names looked up */
}

/* --- the clock ------------------------------------------------------------------------------- */

static void periodic_update(u32_t now)
{
    for (int i = 0; i < lwip_num_cyclic_timers; i++) {
        const bool work = has_work(lwip_cyclic_timers[i].handler);
        if (work && !s_periodic[i].on) s_periodic[i].due = now + lwip_cyclic_timers[i].interval_ms;
        s_periodic[i].on = work;
    }
}

static u32_t sleep_until_next(u32_t now)
{
    u32_t left = SYS_TIMEOUTS_SLEEPTIME_INFINITE;
    periodic_update(now);
    for (int i = 0; i < lwip_num_cyclic_timers; i++)
        if (s_periodic[i].on)
            left = LWIP_MIN(left, before(now, s_periodic[i].due) ? s_periodic[i].due - now : 0);
    if (s_once) left = LWIP_MIN(left, before(now, s_once->time) ? s_once->time - now : 0);
    return left;
}

void sys_timeouts_init(void)
{
    LWIP_ASSERT("a periodic timer more than PERIODIC_MAX", lwip_num_cyclic_timers <= PERIODIC_MAX);
}

u32_t sys_timeouts_sleeptime(void)
{
    LWIP_ASSERT_CORE_LOCKED();
    return sleep_until_next(sys_now());
}

u32_t sys_check_timeouts(void)
{
    LWIP_ASSERT_CORE_LOCKED();
    const u32_t now = sys_now();
    PBUF_CHECK_FREE_OOSEQ();

    for (int i = 0; i < lwip_num_cyclic_timers; i++) {
        const struct lwip_cyclic_timer *t = &lwip_cyclic_timers[i];
        periodic_t *p = &s_periodic[i];
        if (!p->on || before(now, p->due)) continue;
        /* The next one keeps the pace, unless a whole period was missed. */
        p->due += t->interval_ms;
        if (before(p->due, now)) p->due = now + t->interval_ms;
        if (t->handler == dhcp_fine_tmr) dhcp_tick();
        else                             t->handler();
    }
    while (s_once && !before(now, s_once->time)) {
        struct sys_timeo *t = s_once;
        const sys_timeout_handler handler = t->h;
        void *arg = t->arg;
        s_once = t->next;
        mem_free(t);
        if (handler) handler(arg);
    }
    return sleep_until_next(sys_now());
}

/* After a long sleep: every wait starts again from now. */
void sys_restart_timeouts(void)
{
    const u32_t now = sys_now();
    for (int i = 0; i < lwip_num_cyclic_timers; i++) s_periodic[i].on = false;
    if (!s_once) return;
    const u32_t base = s_once->time;
    for (struct sys_timeo *t = s_once; t; t = t->next) t->time = t->time - base + now;
}

/* --- one-shot timers ------------------------------------------------------------------------- */

void sys_timeout(u32_t msecs, sys_timeout_handler handler, void *arg)
{
    LWIP_ASSERT_CORE_LOCKED();
    struct sys_timeo *t = mem_malloc(sizeof(*t));
    LWIP_ASSERT("no memory for a timer", t != NULL);
    if (!t) return;
    *t = (struct sys_timeo){ .time = sys_now() + msecs, .h = handler, .arg = arg };
    struct sys_timeo **at = &s_once;
    while (*at && !before(t->time, (*at)->time)) at = &(*at)->next;
    t->next = *at;
    *at = t;
}

void sys_untimeout(sys_timeout_handler handler, void *arg)
{
    LWIP_ASSERT_CORE_LOCKED();
    for (struct sys_timeo **at = &s_once; *at; at = &(*at)->next) {
        struct sys_timeo *t = *at;
        if (t->h != handler || t->arg != arg) continue;
        *at = t->next;
        mem_free(t);
        return;
    }
}
