/*
 * ESP-IDF lwIP start — the one place that knows how IDF's lwIP wants to be
 * brought up (ADR 013 addendum, OSAL-04). The portable WiFi driver calls
 * hal_lwip_start() and never sees the TCP ISN hook or CONFIG_LWIP_*.
 */
#include "duneos/hal_lwip.h"

#include "duneos/osal.h"

#include "lwip/tcpip.h"
#include "lwip/stats.h"
#ifdef CONFIG_LWIP_HOOK_TCP_ISN_DEFAULT
#include "esp_log.h"
#include "esp_random.h"
#include "lwip_default_hooks.h"
#endif

#include <errno.h>
#include <string.h>

#define LWIP_START_TIMEOUT_MS 5000

static void tcpip_ready(void *arg)
{
    osal_sem_give((osal_sem_t)arg);
}

/* What esp_netif_init() used to do for us: seed the TCP initial sequence
 * numbers and start the TCP/IP thread, returning once it runs. */
int hal_lwip_start(void)
{
    /* A component that calls esp_netif_init() would have started the thread already;
     * a second tcpip_init would start a second one. */
    if (sys_thread_tcpip(LWIP_CORE_IS_TCPIP_INITIALIZED)) return 0;
#ifdef CONFIG_LWIP_HOOK_TCP_ISN_DEFAULT
    uint8_t secret[16];
    esp_fill_random(secret, sizeof(secret));
    lwip_init_tcp_isn(esp_log_timestamp(), secret);
#endif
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

#if CONFIG_DUNEOS_DIAG_OSAL_CONFORMANCE
#include "duneos/diag_lwip.h"

int duneos_diag_on_lwip(void (*fn)(void *), void *arg)
{
    int rc = hal_lwip_start();
    return rc != 0 ? rc : tcpip_callback(fn, arg) == ERR_OK ? 0 : -ENOMEM;
}
#endif
