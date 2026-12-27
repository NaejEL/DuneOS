/*
 * lwIP's typed allocations (lwip/memp.h) on the heap, in place of its core/memp.c, which bounds
 * nothing when it uses the heap: a peer that opens and closes connections would fill it with
 * connections in TIME_WAIT. The number of TCP connections is held to MEMP_NUM_TCP_PCB here, and
 * lwIP then reuses the oldest closing one, as it does with a pool.
 */

#include "lwip/opt.h"
#include "lwip/api.h"
#include "lwip/etharp.h"
#include "lwip/igmp.h"
#include "lwip/ip4_frag.h"
#include "lwip/mem.h"
#include "lwip/memp.h"
#include "lwip/netbuf.h"
#include "lwip/netdb.h"
#include "lwip/priv/api_msg.h"
#include "lwip/priv/sockets_priv.h"
#include "lwip/priv/tcp_priv.h"
#include "lwip/priv/tcpip_priv.h"
#include "lwip/raw.h"
#include "lwip/stats.h"
#include "lwip/sys.h"
#include "lwip/timeouts.h"
#include "lwip/udp.h"

#define LWIP_MEMPOOL(name, num, size, desc) LWIP_MEMPOOL_DECLARE(name, num, size, desc)
#include "lwip/priv/memp_std.h"

const struct memp_desc *const memp_pools[MEMP_MAX] = {
#define LWIP_MEMPOOL(name, num, size, desc) &memp_##name,
#include "lwip/priv/memp_std.h"
};

static u16_t s_tcp_pcbs;

void memp_init_pool(const struct memp_desc *desc)
{
    LWIP_UNUSED_ARG(desc);
#if MEMP_STATS
    desc->stats->name = desc->desc;
#endif
}

void memp_init(void)
{
    for (unsigned i = 0; i < MEMP_MAX; i++) {
        memp_init_pool(memp_pools[i]);
#if MEMP_STATS
        lwip_stats.memp[i] = memp_pools[i]->stats;
#endif
    }
}

void *memp_malloc_pool(const struct memp_desc *desc)
{
    void *mem = mem_malloc(desc->size);
#if MEMP_STATS
    SYS_ARCH_DECL_PROTECT(level);
    SYS_ARCH_PROTECT(level);
    if (!mem) desc->stats->err++;
    else if (++desc->stats->used > desc->stats->max) desc->stats->max = desc->stats->used;
    SYS_ARCH_UNPROTECT(level);
#endif
    return mem;
}

void memp_free_pool(const struct memp_desc *desc, void *mem)
{
    LWIP_UNUSED_ARG(desc);
    if (!mem) return;
#if MEMP_STATS
    SYS_ARCH_DECL_PROTECT(level);
    SYS_ARCH_PROTECT(level);
    desc->stats->used--;
    SYS_ARCH_UNPROTECT(level);
#endif
    mem_free(mem);
}

/* lwIP drops the connections in TIME_WAIT, LAST_ACK and CLOSING itself when there is no room. One
 * whose peer never closes its half stays 20 s in FIN_WAIT: with nothing else to give, the oldest. */
static bool fin_wait_dropped(void)
{
    if (tcp_tw_pcbs) return false;
    struct tcp_pcb *oldest = NULL;
    for (struct tcp_pcb *p = tcp_active_pcbs; p; p = p->next) {
        if (p->state == LAST_ACK || p->state == CLOSING) return false;
        if ((p->state == FIN_WAIT_1 || p->state == FIN_WAIT_2) &&
            (!oldest || (u32_t)(tcp_ticks - p->tmr) > (u32_t)(tcp_ticks - oldest->tmr)))
            oldest = p;
    }
    if (oldest) tcp_abandon(oldest, 0);
    return oldest != NULL;
}

/* The connections belong to lwIP's thread: their count needs no lock. */
void *memp_malloc(memp_t type)
{
    const bool pcb = type == MEMP_TCP_PCB;
    if (pcb && s_tcp_pcbs >= MEMP_NUM_TCP_PCB && !fin_wait_dropped()) return NULL;
    void *mem = memp_malloc_pool(memp_pools[type]);
    if (pcb && mem) s_tcp_pcbs++;
    return mem;
}

void memp_free(memp_t type, void *mem)
{
    if (type == MEMP_TCP_PCB && mem) s_tcp_pcbs--;
    memp_free_pool(memp_pools[type], mem);
}
