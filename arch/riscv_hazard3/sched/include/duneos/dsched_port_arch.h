/*
 * dsched_port_arch.h — the scheduler port for machine-mode RV32 cores, first the RP2350's Hazard3 (ADR 088).
 *
 * The chip half (arch/rp2350/sched, or the QEMU machine of tests/qemu/riscv) supplies "duneos/dsched_chip.h".
 * A task that does not run has one frame of 32 words in its stack; dsched_riscv.h gives its layout.
 */
#ifndef DUNEOS_DSCHED_PORT_ARCH_H
#define DUNEOS_DSCHED_PORT_ARCH_H

#include <stdbool.h>
#include <stdint.h>

#include "duneos/dsched_chip.h"

#define DSCHED_NUM_CORES       DSCHED_CHIP_CORES
#define DSCHED_PORT_CTX_BYTES  128u
#define DSCHED_STACK_ALIGN     16u

/* The state is mstatus.MIE itself, in its place in the register. */
static inline uint32_t dsched_port_irq_off(void)
{
    uint32_t prev;
    __asm__ volatile("csrrci %0, mstatus, 8" : "=r"(prev) : : "memory");
    return prev & 8u;
}
#define dsched_port_irq_off dsched_port_irq_off

/* An interrupt pending in mip is taken before the instruction after this write (privileged ISA, 3.1.9). */
static inline void dsched_port_irq_restore(uint32_t state)
{
    __asm__ volatile("csrs mstatus, %0" : : "r"(state) : "memory");
}
#define dsched_port_irq_restore dsched_port_irq_restore

/* mscratch is 0 exactly while a handler runs. */
static inline bool dsched_port_in_irq(void)
{
    uint32_t cpu;
    __asm__ volatile("csrr %0, mscratch" : "=r"(cpu));
    return cpu == 0u;
}
#define dsched_port_in_irq dsched_port_in_irq

#endif
