/*
 * contract_main.c — the port-contract suite (tests/host/sched/contract) on the two LX7 cores of the ESP32-S3. The suite
 * brings its own stand-in for the scheduler core. Core 0 starts with interrupts masked and core 1 with them on, because
 * the first entry must work in both states (dsched_port.h).
 */
#include "soc/systimer_reg.h"

#include "contract.h"
#include "duneos/dsched.h"
#include "image.h"

#define R(addr) (*(volatile uint32_t *)(uintptr_t)(addr))

const char image_name[] = "contract";

const int contract_lock_handoff_required = 1;
const unsigned contract_lock_iters = 100000u;
#ifdef IMAGE_ON_QEMU
/* Each core is a thread of the PC, which may stop one anywhere, and QEMU's timers come from its main loop. */
const unsigned contract_lock_handoff_misses_allowed = 40u;
const int contract_timer_unmask_sync = 0;
const uint64_t contract_hang_us = 60000000u;
#else
const unsigned contract_lock_handoff_misses_allowed = 0u;
const int contract_timer_unmask_sync = 1;
const uint64_t contract_hang_us = 2000000u;
#endif

void contract_beat(void)
{
    unsigned c = dsched_port_core_id();
    image_beat(c);
    if (c == 0u) {
        static uint32_t n;
        if ((++n & 63u) == 0u) {
            image_poll();
        }
    }
}

void contract_puts(const char *s)
{
    image_print(s);
}

void contract_test_started(const char *name)
{
    image_doing(name);
}

uint64_t contract_wall_us(void)
{
    return image_wall_us();
}

void contract_hang_dump(void)
{
    dsched_port_panic("the other core hangs");
}

/* The counter is stopped by nothing: a load moves it at once. */
void contract_clock_set(uint64_t now_us)
{
    if (now_us < dsched_port_now_us()) {
        dsched_port_panic("the clock was set back");
    }
    uint64_t ticks = now_us << 4;
    R(SYSTIMER_UNIT0_LOAD_HI_REG) = (uint32_t)(ticks >> 32);
    R(SYSTIMER_UNIT0_LOAD_LO_REG) = (uint32_t)ticks;
    R(SYSTIMER_UNIT0_LOAD_REG) = 1u;
}

/* The partner task does nothing but switch back by now, and both tasks have used both coprocessors. */
static void measure_switch(void)
{
    uint32_t best = UINT32_MAX;
    for (unsigned i = 0; i < 100u; i++) {
        uint32_t t0, t1;
        __asm__ volatile("rsr.ccount %0" : "=a"(t0));
        dsched_port_switch_request();
        __asm__ volatile("rsr.ccount %0" : "=a"(t1));
        best = t1 - t0 < best ? t1 - t0 : best;
    }
    image_printf("two switches with every register file in use: %u cycles\r\n", (unsigned)best);
}

void contract_exit(int rc)
{
    if (rc == 0) {
        measure_switch();
    }
    image_printf("contract %s (%d)\r\n", rc == 0 ? "PASSED" : "FAILED", rc);
    image_finished();
    for (;;) {
        image_beat(0u);
        image_beat(1u);
        image_poll();
    }
}

void image_core1_main(void)
{
    __asm__ volatile("rsil a2, 0" : : : "a2");
    dsched_start(NULL, 0u);
    for (;;) {
    }
}

void image_main(void)
{
    dsched_init(NULL);
    image_start_core1();
    image_print("contract suite, two cores\r\n");
    dsched_start(NULL, 0u);
    for (;;) {
    }
}
