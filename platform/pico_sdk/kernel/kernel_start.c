/*
 * The kernel's start on the RP2350: clocks, watchdog, the scheduler on both cores, then the boot task, which
 * runs the neutral boot (kernel/duneos_boot). Entered from Reset_Handler with interrupts masked.
 */
#include <stdint.h>

#include "bare.h"
#include "bare_internal.h"
#include "board_port.h"
#include "boot_record.h"
#include "kernel_irq.h"
#include "kernel_platform.h"
#include "rp2350_hal.h"
#include "rp2350_park.h"

#include "duneos/boot.h"
#include "duneos/osal.h"
#include "duneos/sys_backend.h"
#include "duneos_posix.h"

#include "hardware/regs/resets.h"
#include "hardware/ticks.h"

#define IDLE_STACK      1024u
#define BEAT_PERIOD_MS  20u
#define ROSC_MHZ        12u   /* close enough for the watchdog's millisecond before the crystal runs */

static uint8_t s_idle[2][IDLE_STACK] __attribute__((aligned(16)));

const char *bare_image_name(void)
{
    return "duneos";
}

static const char *task_name(void)
{
    return osal_task_name(NULL);
}

static void beat_task(void *arg)
{
    unsigned core = (unsigned)(uintptr_t)arg;
    bool steady = false;
    for (;;) {
        bare_core_beat(core);
        if (core == 0u) {
            bare_watchdog_service();
            if (!steady && bare_uptime_ms() > BOOT_STEADY_MS) {
                boot_record_steady();
                steady = true;
            }
        }
        osal_delay_ms(BEAT_PERIOD_MS);
    }
}

static void boot_task(void *arg)
{
    (void)arg;
    duneos_posix_stdio_open();
    duneos_boot_run();
    osal_task_delete(NULL);
}

static void core1_main(void)
{
    BOARD_CORE1_SETUP();
    rp2350_park_join();
    BOARD_IRQS_ON();
    dsched_start(s_idle[1], IDLE_STACK);
}

static void make_tasks(void)
{
    static const char *const names[2] = { "beat0", "beat1" };
    for (unsigned core = 0; core < 2u; core++) {
        osal_task_config_t cfg = { .name = names[core], .func = beat_task, .arg = (void *)(uintptr_t)core,
                                   .stack_size = 1024, .priority = DUNEOS_SYS_BEAT_PRIORITY, .core_id = (int)core };
        if (osal_task_create(&cfg, NULL) != 0) dsched_port_panic("no memory for the first tasks");
    }
    osal_task_config_t boot = { .name = "main", .func = boot_task, .stack_size = KERNEL_BOOT_STACK, .priority = 2,
                                .core_id = 0 };
    if (osal_task_create(&boot, NULL) != 0) dsched_port_panic("the boot task did not start");
}

void bare_start(void)
{
    tick_start(TICK_WATCHDOG, ROSC_MHZ);
    boot_record_begin();
    rp2350_unreset(RESETS_RESET_TIMER0_BITS);
    bare_watchdog_arm();
    bare_clocks_init();

    BOARD_CORE0_SETUP();
    kernel_gpio_irq_start();
    dsched_rp2350_clock_init();
    bare_set_task_name_hook(task_name);
    if (!duneos_posix_heap_start()) dsched_port_panic("the heap's memory does not fit its table");
    dsched_init(osal_dsched_hooks());
    if (osal_dsched_start() != 0) dsched_port_panic("the timer service did not start");
    make_tasks();
    if (BOARD_START_CORE1(core1_main) == 0) bare_core_register(1u);
    dsched_start(s_idle[0], IDLE_STACK);
    __builtin_unreachable();
}
