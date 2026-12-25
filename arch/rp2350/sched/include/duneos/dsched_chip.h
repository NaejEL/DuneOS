/*
 * duneos/dsched_chip.h — the RP2350's half of the scheduler port that every instruction set shares (SPEC-SCHED-02).
 * Included by the port's duneos/dsched_port_arch.h. Pure C and no instruction set: the same file is compiled for the
 * Cortex-M33 cores and, later, for the Hazard3 cores.
 */
#ifndef DUNEOS_DSCHED_CHIP_H
#define DUNEOS_DSCHED_CHIP_H

#include <stdint.h>

#define DSCHED_ARM_CORES 2u

/* SIO CPUID (datasheet 3.1.2, SIO base 0xd0000000, offset 0x000): 0 or 1, the same address on both cores. */
static inline unsigned dsched_port_core_id(void)
{
    return *(volatile uint32_t *)(uintptr_t)0xD0000000u;
}
#define dsched_port_core_id dsched_port_core_id

#endif
