/*
 * contract_main.c — the port-contract suite (tests/host/sched/contract) on the two Cortex-M33 cores of the RP2350,
 * the first thing a board session runs (SPEC-SCHED-02). The suite brings its own stand-in for the scheduler core, so
 * this image cannot hold the real core: the OSAL conformance image is the second one. Each line of the suite goes to
 * the log kept in RAM; the last line is "contract PASSED" or "contract FAILED". Core 0 starts the scheduler with
 * interrupts masked and core 1 with them on, because the first entry must work in both states (dsched_port.h).
 * Built by `dbt flash kernel --ram --conformance=contract`: see platform/pico_sdk/images/contract.txt.
 */
#include <stdint.h>

#include "arm_cpu.h"
#include "bare.h"
#include "bare_fmt.h"
#include "board_common.h"
#include "contract.h"
#include "duneos/dsched.h"
#include "dsched_armv8m.h"
#include "dsched_rp2350.h"
#include "rp2350_sio.h"

void dsched_rp2350_install_vectors(void (**table)(void));

#define IDLE_STACK 512u
#define INTERRUPT_STACK 4096u
#define TIMER0_TIMERAWL 0x400b0028u

const int contract_lock_handoff_required = 1;
const unsigned contract_lock_handoff_misses_allowed = 0u;
const unsigned contract_lock_iters = 100000u;
const int contract_timer_unmask_sync = 1;

static uint8_t g_idle[2][IDLE_STACK] __attribute__((aligned(8)));

static uint32_t raw_us(void)
{
    return *(volatile uint32_t *)(uintptr_t)TIMER0_TIMERAWL;
}

/* Fed from wherever the suite waits or computes for long. Core 0 also serves USB, at most every 2 ms: the poll is
 * heavy and the suite spins in tight loops. */
static void beat(void)
{
    unsigned core = (unsigned)dsched_port_core_id();
    bare_core_beat(core);
    if (core == 0u) {
        static uint32_t last;
        uint32_t now = raw_us();
        if (now - last >= 2000u) {
            last = now;
            bare_usb_poll();
            bare_status_poll();
        }
    }
}

void contract_beat(void)
{
    beat();
}

/* Shorter than the watchdog (3 s): a core that waits too long for the other says which test it was in. */
const uint64_t contract_hang_us = 1500u * 1000u;

void contract_test_started(const char *name)
{
    bare_run_test(name);
}

const char *bare_image_name(void)
{
    return "contract";
}

void contract_puts(const char *s)
{
    bare_print(s);
    beat();
}

extern const unsigned contract_test_count;

void contract_exit(int rc)
{
    bare_printf("contract %s (%d)\r\n", rc == 0 ? "PASSED" : "FAILED", rc);
    if (rc > 1) {
        bare_printf("stopped inside the test %s: the run is not finished\r\n", bare_run_test_name());
    } else {
        bare_run_end(contract_test_count, rc != 0 ? 1u : 0u);
    }
    bare_status_set(rc == 0 ? BARE_STATE_PASSED : BARE_STATE_FAILED);
    for (;;) {
        beat();
    }
}

/* Sets MTIME while it is stopped, low half first: the timer is shared and no comparator is armed (contract.h). */
void contract_clock_set(uint64_t now_us)
{
    if (now_us < dsched_port_now_us()) {
        dsched_port_panic("the clock was set back");
    }
    RP2350_SIO(SIO_MTIME_CTRL) &= ~SIO_MTIME_CTRL_EN;
    RP2350_SIO(SIO_MTIME) = (uint32_t)now_us;
    RP2350_SIO(SIO_MTIMEH) = (uint32_t)(now_us >> 32);
    RP2350_SIO(SIO_MTIME_CTRL) |= SIO_MTIME_CTRL_EN;
}

/* TIMER0 counts microseconds from reset and contract_clock_set() does not move it. */
uint64_t contract_wall_us(void)
{
    beat();
    return *(volatile uint32_t *)(uintptr_t)TIMER0_TIMERAWL;
}

void contract_hang_dump(void)
{
    bare_printf("hang: core %u\r\n", (unsigned)dsched_port_core_id());
}

static void core_setup(unsigned core, arm_isr_t *vectors, uint32_t stack_top)
{
    arm_core_init(vectors);
    dsched_arm_core_init(core, stack_top - INTERRUPT_STACK + 32u);
    dsched_rp2350_core_irqs();
}

static void core1_main(void)
{
    core_setup(1u, __vectors_core1, (uint32_t)(uintptr_t)&__stack_top_core1);
    board_describe(1u);
    arm_cpsie();
    dsched_start(g_idle[1], IDLE_STACK);
    for (;;) {
    }
}

void bare_main(void)
{
    arm_cpsid();
    dsched_rp2350_install_vectors((void (**)(void))__vectors_core0);
    for (unsigned i = 0; i < ARM_VECTOR_COUNT; i++) {
        __vectors_core1[i] = __vectors_core0[i];
    }
    __vectors_core1[0] = (arm_isr_t)&__stack_top_core1;
    core_setup(0u, __vectors_core0, (uint32_t)(uintptr_t)&__stack_top_core0);
    bare_run_begin();
    board_describe(0u);
    bare_status_set(BARE_STATE_RUNNING);
    dsched_rp2350_clock_init();
    dsched_init(NULL);
    bare_core_register(1u);
    if (dsched_rp2350_start_core1((uint32_t)(uintptr_t)__vectors_core1, (uint32_t)(uintptr_t)&__stack_top_core1,
                                  (uint32_t)(uintptr_t)core1_main | 1u) != 0) {
        bare_print("core 1 did not answer the boot ROM\r\n");
        contract_exit(3);
    }
    bare_print("contract suite, two cores\r\n");
    dsched_start(g_idle[0], IDLE_STACK);
    for (;;) {
    }
}
