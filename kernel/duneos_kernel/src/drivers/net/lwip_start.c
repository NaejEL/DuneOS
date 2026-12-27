/*
 * lwIP's start and its counters, behind hal_lwip.h: the link drivers see no lwIP type.
 */
#include "duneos/hal_lwip.h"

#include "duneos/osal.h"

#include "lwip/tcpip.h"
#include "lwip/stats.h"

#include <errno.h>
#include <string.h>

#define LWIP_START_TIMEOUT_MS 5000

static void tcpip_ready(void *arg)
{
    osal_sem_give((osal_sem_t)arg);
}

int hal_lwip_start(void)
{
    if (sys_thread_tcpip(LWIP_CORE_IS_TCPIP_INITIALIZED)) return 0;
    osal_sem_t ready = osal_sem_create_binary();
    if (!ready) return -ENOMEM;
    tcpip_init(tcpip_ready, ready);
    int rc = osal_sem_take(ready, LWIP_START_TIMEOUT_MS);
    osal_sem_destroy(ready);
    return rc == 0 ? 0 : -ETIMEDOUT;
}

#if LWIP_STATS && MEMP_STATS
static void row_of(hal_lwip_stat_row_t *r, const struct stats_mem *m)
{
    memset(r, 0, sizeof(*r));
    if (m->name) strncpy(r->name, m->name, sizeof(r->name) - 1);
    r->avail = (uint32_t)m->avail;
    r->used  = (uint32_t)m->used;
    r->max   = (uint32_t)m->max;
    r->err   = (uint32_t)m->err;
}

int hal_lwip_stats(hal_lwip_stats_t *out)
{
    memset(out, 0, sizeof(*out));
    for (int i = 0; i < MEMP_MAX && out->npools < HAL_LWIP_STATS_POOLS; i++) {
        if (!lwip_stats.memp[i]) continue;
        row_of(&out->pool[out->npools++], lwip_stats.memp[i]);
    }
#if MEM_STATS
    row_of(&out->mem, &lwip_stats.mem);
    out->has_mem = 1;
#endif
    return 0;
}
#else
int hal_lwip_stats(hal_lwip_stats_t *out)
{
    memset(out, 0, sizeof(*out));
    return -EOPNOTSUPP;
}
#endif
