/*
 * ESP-IDF lwIP start — the one place that knows how IDF's lwIP wants to be
 * brought up (ADR 013 addendum, OSAL-04). The portable WiFi driver calls
 * hal_lwip_start() and never sees the TCP ISN hook or CONFIG_LWIP_*.
 */
#include "duneos/hal_lwip.h"

#include "duneos/osal.h"

#include "lwip/tcpip.h"
#ifdef CONFIG_LWIP_HOOK_TCP_ISN_DEFAULT
#include "esp_log.h"
#include "esp_random.h"
#include "lwip_default_hooks.h"
#endif

#include <errno.h>

#define LWIP_START_TIMEOUT_MS 5000

static void tcpip_ready(void *arg)
{
    osal_sem_give((osal_sem_t)arg);
}

/* What esp_netif_init() used to do for us: seed the TCP initial sequence
 * numbers and start the TCP/IP thread, returning once it runs. */
int hal_lwip_start(void)
{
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
