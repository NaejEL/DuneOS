/*
 * duneos/dsched_chip.h — stand-in for the RP2350 chip header, for the host test of arch/rp2350/sched (SPEC-SCHED-02):
 * the core number comes from the fake SIO of the test instead of the CPUID register.
 */
#ifndef DUNEOS_DSCHED_CHIP_H
#define DUNEOS_DSCHED_CHIP_H

#include <stdint.h>

#define DSCHED_CHIP_CORES 2

extern unsigned fake_sio_core;

static inline unsigned dsched_port_core_id(void)
{
    return fake_sio_core;
}
#define dsched_port_core_id dsched_port_core_id

#endif
