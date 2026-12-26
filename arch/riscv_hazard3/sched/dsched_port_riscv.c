/*
 * dsched_port_riscv.c — the RISC-V half of the scheduler port (dsched_port.h, ADR 088): the first context, the switch
 * request, the wait for interrupt, the core's set-up. The traps are in dsched_trap_riscv.S.
 */
#include <stddef.h>

#include "duneos/dsched.h"
#include "dsched_riscv.h"

#define MSTATUS_TASK 0x1880u   /* MPP = machine, MPIE = 1: what mret turns into a task with interrupts on */

_Static_assert(offsetof(dsched_riscv_cpu_t, t0) == DSCHED_RV_C_T0, "cpu layout");
_Static_assert(offsetof(dsched_riscv_cpu_t, t1) == DSCHED_RV_C_T1, "cpu layout");
_Static_assert(offsetof(dsched_riscv_cpu_t, limit) == DSCHED_RV_C_LIMIT, "cpu layout");
_Static_assert(offsetof(dsched_riscv_cpu_t, irq_sp) == DSCHED_RV_C_IRQ_SP, "cpu layout");
_Static_assert(DSCHED_RV_FRAME == DSCHED_PORT_CTX_BYTES, "frame size");

static dsched_riscv_cpu_t g_cpu[DSCHED_NUM_CORES] __attribute__((aligned(32)));

void dsched_riscv_enter(dsched_riscv_cpu_t *cpu, void *frame) __attribute__((noreturn));

/* The lowest address a task may use: above the core's guard words and one aligned PMP zone. */
static uint32_t stack_limit(uintptr_t stack)
{
    uintptr_t zone = (stack + DSCHED_STACK_GUARD_BYTES + DSCHED_RV_GUARD - 1u) & ~(uintptr_t)(DSCHED_RV_GUARD - 1u);
    return (uint32_t)(zone + DSCHED_RV_GUARD);
}

void *dsched_port_ctx_init(void *stack, uint32_t size, void (*entry)(void *), void *arg)
{
    uintptr_t top = ((uintptr_t)stack + size) & ~(uintptr_t)15u;
    uint32_t *f = (uint32_t *)(top - DSCHED_RV_FRAME);
    for (unsigned i = 0; i < DSCHED_RV_FRAME / 4u; i++) {
        f[i] = 0u;
    }
    f[DSCHED_RV_F_RA / 4] = (uint32_t)(uintptr_t)&dsched_task_exit;
    f[DSCHED_RV_F_A0 / 4] = (uint32_t)(uintptr_t)arg;
    f[DSCHED_RV_F_MEPC / 4] = (uint32_t)(uintptr_t)entry;
    f[DSCHED_RV_F_MSTATUS / 4] = MSTATUS_TASK;
    f[DSCHED_RV_F_LIMIT / 4] = stack_limit((uintptr_t)stack);
    return f;
}

void dsched_port_switch_request(void)
{
    dsched_irq_t s = dsched_port_irq_off();
    dsched_riscv_cpu_t *cpu = &g_cpu[dsched_port_core_id()];
    if (cpu->first == 0u) {
        dsched_riscv_pend_switch();
    } else if (!dsched_port_in_irq()) {
        cpu->first = 0u;
        void *frame = dsched_switch(NULL);
        /* From here on handlers start at the top of the stack this code runs on: it never returns. */
        cpu->irq_sp = cpu->irq_top;
        dsched_riscv_enter(cpu, frame);
    }
    dsched_port_irq_restore(s);
}

void dsched_port_idle_wait(void)
{
    __asm__ volatile("fence\n\twfi" : : : "memory");
}

__attribute__((weak)) void dsched_riscv_report(const char *why)
{
    (void)why;
}

void dsched_port_panic(const char *why)
{
    (void)dsched_port_irq_off();
    dsched_riscv_report(why);
    for (;;) {
        __asm__ volatile("wfi");
    }
}

void dsched_riscv_core_init(unsigned core, uint32_t irq_stack_bottom, uint32_t irq_stack_top)
{
    dsched_riscv_cpu_t *cpu = &g_cpu[core];
    cpu->limit = 0u;
    cpu->irq_sp = 0u;
    cpu->irq_top = irq_stack_top;
    cpu->first = 1u;
    __asm__ volatile("csrw mscratch, %0" : : "r"(cpu));
    __asm__ volatile("csrw mtvec, %0" : : "r"((uint32_t)(uintptr_t)&dsched_riscv_vectors | 1u));
    uint32_t zone = (irq_stack_bottom >> 2) | (DSCHED_RV_GUARD / 8u - 1u);
    /* Until the first task both regions guard this stack. Never address 0: TinyUSB writes there, which the ROM ignores. */
    __asm__ volatile("csrw pmpaddr0, %0" : : "r"(zone));
    __asm__ volatile("csrw pmpaddr1, %0" : : "r"(zone));
    dsched_riscv_guard_on();
    dsched_riscv_irq_init();
}

#define CSR(name) ({ uint32_t v_; __asm__ volatile("csrr %0, " #name : "=r"(v_)); (unsigned)v_; })

void dsched_riscv_describe(unsigned core, void (*print)(const char *fmt, ...))
{
    print("core %u: hart %u MISA %08x MIMPID %08x MSTATUS %08x MIE %08x\r\n", core, CSR(mhartid), CSR(misa),
          CSR(mimpid), CSR(mstatus), CSR(mie));
    print("core %u: MTVEC %08x PMPCFG %08x PMPADDR0 %08x PMPADDR1 %08x\r\n", core, CSR(mtvec), CSR(pmpcfg0),
          CSR(pmpaddr0), CSR(pmpaddr1));
}
