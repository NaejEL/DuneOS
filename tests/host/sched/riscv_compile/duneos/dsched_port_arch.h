/*
 * duneos/dsched_port_arch.h — the instruction-set half of the port for the check of SPEC-SCHED-02 AC16: just enough
 * of a RISC-V port (machine-mode interrupt mask through mstatus.MIE) for the core and the RP2350 files that every
 * instruction set shares to compile and link. Not a port: it has no context switch.
 */
#ifndef DUNEOS_DSCHED_PORT_ARCH_H
#define DUNEOS_DSCHED_PORT_ARCH_H

#include "duneos/dsched_chip.h"

#define DSCHED_NUM_CORES       DSCHED_CHIP_CORES
#define DSCHED_PORT_CTX_BYTES  128u
#define DSCHED_STACK_ALIGN     16u

static inline uint32_t dsched_port_irq_off(void)
{
    uint32_t prev;
    __asm__ volatile("csrrci %0, mstatus, 8" : "=r"(prev) : : "memory");
    return ((prev >> 3) & 1u) != 0u ? 0u : 1u;
}
#define dsched_port_irq_off dsched_port_irq_off

static inline void dsched_port_irq_restore(uint32_t state)
{
    if (state == 0u) {
        __asm__ volatile("csrsi mstatus, 8" : : : "memory");
    } else {
        __asm__ volatile("" : : : "memory");
    }
}
#define dsched_port_irq_restore dsched_port_irq_restore

static inline bool dsched_port_in_irq(void)
{
    return false;
}
#define dsched_port_in_irq dsched_port_in_irq

#endif
