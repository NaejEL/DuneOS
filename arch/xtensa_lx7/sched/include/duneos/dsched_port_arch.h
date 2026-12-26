/*
 * dsched_port_arch.h — the scheduler port for the Xtensa LX7 cores, first the ESP32-S3's (ADR 089).
 *
 * The chip half (arch/xtensa_esp32s3/sched) supplies "duneos/dsched_chip.h". A task that does not run has its register
 * windows and one frame in its stack; dsched_xtensa.h gives the frame's layout.
 */
#ifndef DUNEOS_DSCHED_PORT_ARCH_H
#define DUNEOS_DSCHED_PORT_ARCH_H

#include <stdbool.h>
#include <stdint.h>

#include "duneos/dsched_chip.h"

#define DSCHED_NUM_CORES       DSCHED_CHIP_CORES
#define DSCHED_PORT_CTX_BYTES  160u
#define DSCHED_STACK_ALIGN     16u

/* Levels 1 to 3, the ones C code may serve. Levels 4 and up stay on and never call the scheduler. */
static inline uint32_t dsched_port_irq_off(void)
{
    uint32_t ps;
    __asm__ volatile("rsil %0, 3" : "=a"(ps) : : "memory");
    return ps;
}
#define dsched_port_irq_off dsched_port_irq_off

static inline void dsched_port_irq_restore(uint32_t state)
{
    __asm__ volatile("wsr.ps %0\n\trsync" : : "a"(state) : "memory");
}
#define dsched_port_irq_restore dsched_port_irq_restore

/* PS.UM is 1 in a task and 0 in a handler. */
static inline bool dsched_port_in_irq(void)
{
    uint32_t ps;
    __asm__ volatile("rsr.ps %0" : "=a"(ps));
    return (ps & 0x20u) == 0u;
}
#define dsched_port_in_irq dsched_port_in_irq

#endif
