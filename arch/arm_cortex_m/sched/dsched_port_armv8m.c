/*
 * dsched_port_armv8m.c — the Arm half of the scheduler port (dsched_port.h, ADR 088): the first context, the
 * switch, the wait for interrupt, the core's set-up. Written for Armv8-M Mainline with or without the
 * single-precision FPU (__ARM_FP); what depends on the chip (core number, lock, timer, directed interrupt)
 * is in the chip half.
 *
 * The switch is PendSV, at the lowest priority, on both cores. Its handler saves PSPLIM, r4-r11 and
 * EXC_RETURN (and s16-s31 when the task used the FPU), calls dsched_switch() on the interrupt stack with
 * interrupts masked, and restores the context it returns. Lazy FPU stacking is off (FPCCR.LSPEN = 0), so no
 * floating-point save is ever pending when dsched_switch() runs.
 */
#include "duneos/dsched.h"
#include "dsched_armv8m.h"

#define EXC_RETURN_THREAD_PSP_BASIC  0xFFFFFFFDu

/* Set by dsched_arm_core_init(); cleared by the first entry of the core. */
static volatile uint8_t g_first[DSCHED_NUM_CORES];

/* --- First context --------------------------------------------------------------------------------- */

void *dsched_port_ctx_init(void *stack, uint32_t size, void (*entry)(void *), void *arg)
{
    uintptr_t top = ((uintptr_t)stack + size) & ~(uintptr_t)7u;
    uint32_t *f = (uint32_t *)(top - DSCHED_PORT_CTX_BYTES);
    for (unsigned i = 0; i < DSCHED_PORT_CTX_BYTES / 4u; i++) {
        f[i] = 0u;
    }
    f[0] = (uint32_t)((uintptr_t)stack + DSCHED_ARM_STACK_LIMIT_OFFSET);
    f[9] = EXC_RETURN_THREAD_PSP_BASIC;
    f[10] = (uint32_t)(uintptr_t)arg;
    f[15] = (uint32_t)(uintptr_t)&dsched_task_exit | 1u;
    f[16] = (uint32_t)(uintptr_t)entry & ~1u;
    f[17] = 0x01000000u;
    return f;
}

/* --- Switch request and the first entry ------------------------------------------------------------ */

void dsched_arm_enter(void *sp) __attribute__((noreturn));

__asm__(
    ".syntax unified\n"
    ".thumb\n"
    ".section .text.dsched_arm_enter,\"ax\",%progbits\n"
    ".global dsched_arm_enter\n"
    ".type dsched_arm_enter, %function\n"
    ".thumb_func\n"
    "dsched_arm_enter:\n"
    /* The interrupt stack is empty from here on: MSP goes back to the top the vector table gave. */
    "ldr r1, =0xE000ED08\n"
    "ldr r1, [r1]\n"
    "ldr r1, [r1]\n"
    "msr msp, r1\n"
    "ldmia r0!, {r1, r4-r11, lr}\n"
    "mov r2, #0\n"
    "msr psplim, r2\n"
    "add r3, r0, #32\n"
    "msr psp, r3\n"
    "msr psplim, r1\n"
    "mov r2, #2\n"
    "msr control, r2\n"
    "isb\n"
    "mov ip, r0\n"
    "ldmia ip, {r0-r3}\n"
    "ldr lr, [ip, #20]\n"
    "ldr ip, [ip, #24]\n"
    "orr ip, ip, #1\n"
    "cpsie i\n"
    "bx ip\n"
    ".ltorg\n"
    ".size dsched_arm_enter, .-dsched_arm_enter\n");

static void first_entry(void)
{
    (void)dsched_port_irq_off();
    unsigned c = dsched_port_core_id();
    g_first[c] = 0u;
    dsched_arm_enter(dsched_switch(NULL));
}

void dsched_port_switch_request(void)
{
    unsigned c = dsched_port_core_id();
    if (g_first[c] != 0u) {
        /* A handler that asks before the core has a task: the first entry will choose anyway. */
        if (!dsched_port_in_irq()) {
            first_entry();
        }
        return;
    }
    DSCHED_ARM_SCS(DSCHED_ARM_ICSR) = DSCHED_ARM_ICSR_PENDSVSET;
    /* Without the ISB a request made with interrupts on is taken a few instructions late. */
    __asm__ volatile("dsb\n\tisb" : : : "memory");
}

/* --- PendSV ------------------------------------------------------------------------------------------ */

#ifdef __ARM_FP
#define SAVE_FP    "tst lr, #0x10\n it eq\n vstmdbeq r0!, {s16-s31}\n"
#define RESTORE_FP "tst lr, #0x10\n it eq\n vldmiaeq r0!, {s16-s31}\n"
#else
#define SAVE_FP
#define RESTORE_FP
#endif

__asm__(
    ".syntax unified\n"
    ".thumb\n"
    ".section .text.PendSV_Handler,\"ax\",%progbits\n"
    ".global PendSV_Handler\n"
    ".type PendSV_Handler, %function\n"
    ".thumb_func\n"
    "PendSV_Handler:\n"
    "mrs r0, psp\n"
    "mrs r1, psplim\n"
    SAVE_FP
    "stmdb r0!, {r1, r4-r11, lr}\n"
    "cpsid i\n"
    "bl dsched_switch\n"
    "ldmia r0!, {r1, r4-r11, lr}\n"
    RESTORE_FP
    "mov r2, #0\n"
    "msr psplim, r2\n"
    "msr psp, r0\n"
    "msr psplim, r1\n"
    "cpsie i\n"
    "bx lr\n"
    ".size PendSV_Handler, .-PendSV_Handler\n");

/* --- Idle ---------------------------------------------------------------------------------------------- */

void dsched_port_idle_wait(void)
{
    __asm__ volatile("dsb\n\twfi" : : : "memory");
}

/* --- Stopping -------------------------------------------------------------------------------------------- */

__attribute__((weak)) void dsched_arm_report(const char *why)
{
    (void)why;
}

void dsched_port_panic(const char *why)
{
    (void)dsched_port_irq_off();
    dsched_arm_report(why);
    for (;;) {
        __asm__ volatile("wfi");
    }
}

/* --- Core set-up ------------------------------------------------------------------------------------------ */

void dsched_arm_irq_enable(unsigned irq, uint8_t priority)
{
    DSCHED_ARM_SCS8(DSCHED_ARM_NVIC_IPR + irq) = priority;
    DSCHED_ARM_SCS(DSCHED_ARM_NVIC_ISER + 4u * (irq / 32u)) = 1u << (irq % 32u);
    __asm__ volatile("dsb\n\tisb" : : : "memory");
}

void dsched_arm_core_init(unsigned core, uint32_t msplim)
{
    g_first[core] = 1u;
    /* Handlers 4..7 are MemManage, BusFault, UsageFault and SecureFault; PendSV is 14, at byte 10 of the block. */
    for (unsigned n = 0; n < 4u; n++) {
        DSCHED_ARM_SCS8(DSCHED_ARM_SHPR_BASE + n) = DSCHED_ARM_PRIO_FAULT;
    }
    DSCHED_ARM_SCS8(DSCHED_ARM_SHPR_BASE + (14u - 4u)) = DSCHED_ARM_PRIO_PENDSV;
    /* STKOFHFNMIGN: a HardFault or NMI handler may run past MSPLIM, so an overflow of the interrupt stack reaches a
     * reporter instead of a lockup (ADR 088, [ARM] list). */
    DSCHED_ARM_SCS(DSCHED_ARM_CCR) |= DSCHED_ARM_CCR_STKALIGN | DSCHED_ARM_CCR_STKOFHFNMIGN;
#ifdef __ARM_FP
    DSCHED_ARM_SCS(DSCHED_ARM_FPCCR) = DSCHED_ARM_FPCCR_ASPEN;
#endif
    if (msplim != 0u) {
        __asm__ volatile("msr msplim, %0" : : "r"(msplim));
    }
    __asm__ volatile("dsb\n\tisb" : : : "memory");
}

/* What the first lines of a board's log print for each core: the registers the port's rules depend on, read back from
 * the hardware, so that a ROM that left one of them different shows before the first test. */
void dsched_arm_describe(unsigned core, void (*print)(const char *fmt, ...))
{
    uint32_t msplim;
    __asm__ volatile("mrs %0, msplim" : "=r"(msplim));
    print("core %u: ACTLR %08x CPACR %08x FPCCR %08x CCR %08x VTOR %08x\r\n", core, (unsigned)DSCHED_ARM_SCS(0x008u),
          (unsigned)DSCHED_ARM_SCS(DSCHED_ARM_CPACR), (unsigned)DSCHED_ARM_SCS(DSCHED_ARM_FPCCR),
          (unsigned)DSCHED_ARM_SCS(DSCHED_ARM_CCR), (unsigned)DSCHED_ARM_SCS(DSCHED_ARM_VTOR));
    print("core %u: MSPLIM %08x MPU_CTRL %08x PendSV %02x SysTick %02x\r\n", core, (unsigned)msplim,
          (unsigned)DSCHED_ARM_SCS(0x0D94u), (unsigned)DSCHED_ARM_SCS8(DSCHED_ARM_SHPR_BASE + (14u - 4u)),
          (unsigned)DSCHED_ARM_SCS8(DSCHED_ARM_SHPR_BASE + (15u - 4u)));
}

/* --- Stack fault: TEMPORARY ------------------------------------------------------------------------------- */

/* One function, to be replaced by the core's dsched_stack_fault() (ADR 088). It relies on two numbers of the
 * core that nothing checks at build time but tools/dbt/tests/test_dsched_arm_guard.py: the guard is four
 * words at the bottom of the stack, and the port sets PSPLIM that many bytes plus the switch reserve above it. */
bool dsched_arm_stack_fault(uint32_t exc_return)
{
    uint32_t cfsr = DSCHED_ARM_SCS(DSCHED_ARM_CFSR);
    uint32_t primask;
    __asm__ volatile("mrs %0, primask" : "=r"(primask));
    bool from_task = (exc_return & 0x0Cu) == 0x0Cu;   /* thread mode on the process stack */
    if ((cfsr & DSCHED_ARM_CFSR_STKOF) == 0u || !from_task || (primask & 1u) != 0u) {
        return false;
    }
#ifdef DSCHED_STACK_GUARD_BYTES
    dsched_stack_fault();
#else
    uint32_t limit;
    __asm__ volatile("mrs %0, psplim" : "=r"(limit));
    *(volatile uint32_t *)(uintptr_t)(limit - DSCHED_ARM_STACK_LIMIT_OFFSET) = 0u;
#endif
    DSCHED_ARM_SCS(DSCHED_ARM_CFSR) = DSCHED_ARM_CFSR_STKOF;
    DSCHED_ARM_SCS(DSCHED_ARM_ICSR) = DSCHED_ARM_ICSR_PENDSVSET;
    __asm__ volatile("dsb" : : : "memory");
    return true;
}
