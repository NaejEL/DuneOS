/* Comparison builds only (DUNEOS_HAL_SDMMC_PROBE=1): what the SDMMC driver measured, every 20 s in the log.
 * The bound to read: a slot waits no longer than the other's longest transfer. */
#include "duneos/driver_init.h"
#include "duneos/hal_sdmmc.h"
#include "duneos/klog.h"
#include "duneos/osal.h"

static void probe(void *arg)
{
    (void)arg;
    duneos_sdmmc_stats_t worst[2] = { 0 };
    for (;;) {
        osal_delay_ms(20000);
        for (unsigned i = 0; i < 2; i++) {
            duneos_sdmmc_stats_t n;
            duneos_hal_sdmmc_stats(i, &n);
            if (n.transfers == worst[i].transfers) continue;
            worst[i].transfers = n.transfers;
            if (n.wait_us > worst[i].wait_us) worst[i].wait_us = n.wait_us;
            if (n.transfer_us > worst[i].transfer_us) worst[i].transfer_us = n.transfer_us;
            klog_i("sdmmc-probe", "slot %u: %u transfers, %u failed, longest wait %u us, longest transfer %u us (since the start: %u, %u)",
                   i, (unsigned)n.transfers, (unsigned)n.failures, (unsigned)n.wait_us, (unsigned)n.transfer_us,
                   (unsigned)worst[i].wait_us, (unsigned)worst[i].transfer_us);
        }
    }
}

static void probe_start(void)
{
    const osal_task_config_t c = { .name = "sdmmc_probe", .func = probe, .stack_size = 3072, .priority = 1, .core_id = OSAL_CORE_ANY };
    osal_task_t task;
    (void)osal_task_create(&c, &task);
}
DUNEOS_DRIVER_REGISTER(9, probe_start);
