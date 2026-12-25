#include "drv_usb_cdc_sync.h"
#include "duneos/osal.h"

static osal_mutex_t    s_write_mutex;
static osal_sem_t      s_rx_sem;
static osal_spinlock_t s_rx_mux = OSAL_SPINLOCK_INIT;

int cdc_sync_init(unsigned rx_capacity)
{
    s_write_mutex = osal_mutex_create();
    s_rx_sem      = osal_sem_create_counting(rx_capacity, 0);
    return (s_write_mutex && s_rx_sem) ? 0 : -1;
}

bool cdc_sync_ready(void)
{
    return s_write_mutex != NULL;
}

bool cdc_rx_ready(void)
{
    return s_rx_sem != NULL;
}

bool cdc_tx_lock(uint32_t timeout_ms, bool forever)
{
    return osal_mutex_lock_timeout(s_write_mutex, forever ? OSAL_WAIT_FOREVER : timeout_ms) == 0;
}

void cdc_tx_unlock(void)
{
    osal_mutex_unlock(s_write_mutex);
}

void cdc_tx_destroy(void)
{
    osal_mutex_t m = s_write_mutex;
    s_write_mutex = NULL;
    if (m) osal_mutex_destroy(m);
}

void cdc_rx_enter(void) { osal_critical_enter(&s_rx_mux); }
void cdc_rx_exit(void)  { osal_critical_exit(&s_rx_mux); }
void cdc_rx_give(void)  { osal_sem_give(s_rx_sem); }

bool cdc_rx_take(uint32_t timeout_ms)
{
    return s_rx_sem && osal_sem_take(s_rx_sem, timeout_ms) == 0;
}

void cdc_sync_yield(void) { osal_delay_ms(1); }
