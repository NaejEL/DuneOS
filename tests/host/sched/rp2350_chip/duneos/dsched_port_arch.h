/*
 * duneos/dsched_port_arch.h — stand-in for the instruction-set half of the port: interrupts are a counter, there is no
 * switch. Just enough for the RP2350 files to compile on the host against the fake SIO of test_dsched_rp2350.c.
 */
#ifndef DUNEOS_DSCHED_PORT_ARCH_H
#define DUNEOS_DSCHED_PORT_ARCH_H

#include <stdbool.h>
#include <stdint.h>

#include "duneos/dsched_chip.h"

#define DSCHED_NUM_CORES       DSCHED_CHIP_CORES
#define DSCHED_PORT_CTX_BYTES  128u
#define DSCHED_STACK_ALIGN     16u

extern unsigned fake_irq_off_depth;

static inline uint32_t dsched_port_irq_off(void)
{
    return fake_irq_off_depth++ == 0u ? 0u : 1u;
}
#define dsched_port_irq_off dsched_port_irq_off

static inline void dsched_port_irq_restore(uint32_t state)
{
    (void)state;
    fake_irq_off_depth--;
}
#define dsched_port_irq_restore dsched_port_irq_restore

static inline bool dsched_port_in_irq(void)
{
    return false;
}
#define dsched_port_in_irq dsched_port_in_irq

#endif
