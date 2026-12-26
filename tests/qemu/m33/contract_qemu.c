/*
 * contract_qemu.c — the port-contract suite on QEMU's Cortex-M33 machines (SPEC-SCHED-02 B2). Core 0 starts
 * the scheduler stand-in with interrupts masked, core 1 with them on: the first entry works whatever the
 * state (dsched_port.h).
 */
#include "contract.h"
#include "duneos/dsched.h"
#include "dsched_armv8m.h"
#include "semihost.h"

extern uint32_t __stack_bottom_core0, __stack_bottom_core1;
const void *qemu_vectors1(void);
void qemu_clock_init(void);
void qemu_core_irqs(void);
void qemu_release_core1(const void *vectors1);

const int contract_lock_handoff_required = 1;
const unsigned contract_lock_handoff_misses_allowed = 20u;
const unsigned contract_lock_iters = 100000u;
const int contract_timer_unmask_sync = 0;
const uint64_t contract_hang_us = 30u * 1000u * 1000u;

void contract_beat(void)
{
}

void contract_test_started(const char *name)
{
    (void)name;
}

#define IDLE_STACK 512u
static uint8_t g_idle[DSCHED_NUM_CORES][IDLE_STACK] __attribute__((aligned(8)));

void contract_puts(const char *s)
{
    sh_puts(s);
}

void qemu_stack_report(void);

void contract_exit(int rc)
{
    qemu_stack_report();
    sh_exit(rc);
}

void contract_clock_set(uint64_t now_us)
{
    qemu_clock_set(now_us);
}

/* The free 100 Hz counter of the FPGA block, which the clock set does not move. */
uint64_t contract_wall_us(void)
{
    return (uint64_t)*(volatile uint32_t *)(uintptr_t)0x40302014u * 10000u;
}

void contract_hang_dump(void)
{
}

static void hex(const char *tag, uint32_t v)
{
    char b[48];
    unsigned n = 0;
    while (*tag != 0) {
        b[n++] = *tag++;
    }
    b[n++] = '=';
    for (int i = 28; i >= 0; i -= 4) {
        b[n++] = "0123456789abcdef"[(v >> i) & 15u];
    }
    b[n++] = ' ';
    b[n] = 0;
    sh_puts(b);
}

void fault_c(uint32_t exc_return, const uint32_t *frame, uint32_t ipsr)
{
    if (dsched_arm_stack_fault(exc_return)) {
        return;
    }
    sh_puts("FAULT: an unexpected fault ");
    hex("ipsr", ipsr);
    hex("exc_return", exc_return);
    hex("cfsr", DSCHED_ARM_SCS(DSCHED_ARM_CFSR));
    hex("hfsr", DSCHED_ARM_SCS(DSCHED_ARM_HFSR));
    hex("pc", frame[6]);
    hex("lr", frame[5]);
    hex("sp", (uint32_t)(uintptr_t)frame);
    sh_puts("\n");
    sh_exit(2);
}

void dsched_arm_report(const char *why)
{
    sh_puts("PANIC: ");
    sh_puts(why);
    sh_puts("\n");
    sh_exit(5);
}

void Unexpected_Handler(void)
{
    sh_puts("FAULT: an unexpected interrupt\n");
    sh_exit(2);
}

/* dsched_port.h rule: the switch, the timer and the directed interrupt share one priority, the lowest, and
 * nothing above the mask calls the core. Read back from the hardware, so a fault that sets another value shows. */
static void check_priorities(void)
{
    uint32_t pendsv = DSCHED_ARM_SCS8(DSCHED_ARM_SHPR_BASE + (14u - 4u));
    uint32_t systick = DSCHED_ARM_SCS8(DSCHED_ARM_SHPR_BASE + (15u - 4u));
    uint32_t ipi = DSCHED_ARM_SCS8(DSCHED_ARM_NVIC_IPR + 6u);
    if (pendsv != systick || (DSCHED_NUM_CORES > 1 && pendsv != ipi) || (pendsv & 0xF0u) != 0xF0u) {
        sh_puts("FAIL: PendSV, SysTick and the directed interrupt are not at one lowest priority\n");
        sh_exit(4);
    }
}

void qemu_main(unsigned core)
{
    uint32_t bottom = core == 0u ? (uint32_t)(uintptr_t)&__stack_bottom_core0 : (uint32_t)(uintptr_t)&__stack_bottom_core1;
    dsched_arm_core_init(core, bottom + 32u);
    qemu_core_irqs();
    if (core == 0u) {
        qemu_clock_init();
        dsched_init(NULL);
#if DSCHED_NUM_CORES > 1
        qemu_release_core1(qemu_vectors1());
#endif
        (void)dsched_port_irq_off();
    } else {
        __asm__ volatile("cpsie i");
    }
    check_priorities();
    dsched_start(g_idle[core], IDLE_STACK);
    for (;;) {
    }
}
