/*
 * dsched_port_arch.h — the scheduler port for ARMv8-M Mainline (Cortex-M33), SPEC-SCHED-02 part B.
 *
 * The chip half (arch/rp2350/sched, or the QEMU machine of tests/qemu/m33) supplies "duneos/dsched_chip.h",
 * which defines DSCHED_CHIP_CORES and the core number (dsched_port_core_id); everything here is the
 * architecture's: masking, the first context, the switch (PendSV), the wait for interrupt.
 *
 * The context a task leaves in its stack, lowest address first (ADR 088):
 *   PSPLIM, r4-r11, EXC_RETURN                10 words, saved by software
 *   s16-s31                                   16 words, only when EXC_RETURN says the task used the FPU
 *   r0-r3, r12, lr, pc, xPSR                  8 words, stacked by the hardware (the FPU frame, when used, above)
 * A first context is the 18 words without the FPU part.
 */
#ifndef DUNEOS_DSCHED_PORT_ARCH_H
#define DUNEOS_DSCHED_PORT_ARCH_H

#include <stdbool.h>
#include <stdint.h>

#include "duneos/dsched_chip.h"

#define DSCHED_NUM_CORES       DSCHED_CHIP_CORES
#define DSCHED_PORT_CTX_BYTES  72u
#define DSCHED_STACK_ALIGN     8u

/* Masks every interrupt of this core with PRIMASK. The compiler barrier keeps a scheduler field in memory
 * across the section (dsched_port.h); the state returned is the PRIMASK the core had. */
static inline uint32_t dsched_port_irq_off(void)
{
    uint32_t primask;
    __asm__ volatile("mrs %0, primask\n\tcpsid i" : "=r"(primask) : : "memory");
    return primask & 1u;
}
#define dsched_port_irq_off dsched_port_irq_off

/* Unmasking is followed by ISB: a pending switch, timer or directed interrupt is taken before the next
 * instruction (ADR 088, [ARM] statement 2). */
static inline void dsched_port_irq_restore(uint32_t state)
{
    if (state == 0u) {
        __asm__ volatile("cpsie i\n\tisb" : : : "memory");
    } else {
        __asm__ volatile("" : : : "memory");
    }
}
#define dsched_port_irq_restore dsched_port_irq_restore

static inline bool dsched_port_in_irq(void)
{
    uint32_t ipsr;
    __asm__ volatile("mrs %0, ipsr" : "=r"(ipsr));
    return ipsr != 0u;
}
#define dsched_port_in_irq dsched_port_in_irq

#endif
