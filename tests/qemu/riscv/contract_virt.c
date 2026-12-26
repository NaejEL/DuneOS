/*
 * contract_virt.c — the port-contract suite on QEMU's riscv32 `virt` machine. Core 0 starts the scheduler stand-in with
 * interrupts masked, core 1 with them on: the first entry works whatever the state (dsched_port.h).
 */
#include "contract.h"
#include "duneos/dsched.h"
#include "semihost.h"
#include "virt.h"

const int contract_lock_handoff_required = 1;
const unsigned contract_lock_handoff_misses_allowed = 20u;
const unsigned contract_lock_iters = 100000u;
const int contract_timer_unmask_sync = 0;
const uint64_t contract_hang_us = 30u * 1000u * 1000u;

#define IDLE_STACK 512u
static uint8_t g_idle[DSCHED_NUM_CORES][IDLE_STACK] __attribute__((aligned(16)));

void contract_beat(void)
{
}

void contract_test_started(const char *name)
{
    (void)name;
}

void contract_puts(const char *s)
{
    sh_puts(s);
}

void contract_exit(int rc)
{
    qemu_stack_report();
    sh_exit(rc);
}

void contract_clock_set(uint64_t now_us)
{
    qemu_clock_set(now_us);
}

/* The machine's real-time clock, in nanoseconds: reading the low word latches a high word both cores share. */
uint64_t contract_wall_us(void)
{
    volatile uint32_t *rtc = (volatile uint32_t *)(uintptr_t)0x101000u;
    uint32_t lo = rtc[0];
    uint32_t hi = rtc[1];
    for (;;) {
        uint32_t lo2 = rtc[0];
        uint32_t hi2 = rtc[1];
        if (hi2 == hi && lo2 >= lo) {
            return (((uint64_t)hi << 32) | lo2) / 1000u;
        }
        lo = lo2;
        hi = hi2;
    }
}

void contract_hang_dump(void)
{
}

void qemu_main(unsigned core)
{
    qemu_core_setup(core);
    if (core == 0u) {
        dsched_init(0);
#if DSCHED_NUM_CORES > 1
        qemu_start_core1();
#endif
    } else {
        rv_irqs_on();
    }
    dsched_start(g_idle[core], IDLE_STACK);
    for (;;) {
    }
}
