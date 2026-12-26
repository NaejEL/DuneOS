/* The chip half of the scheduler port on QEMU's MPS2 AN505 (one core) and AN521 (two): SPEC-SCHED-02 B2. */
#ifndef DUNEOS_DSCHED_CHIP_H
#define DUNEOS_DSCHED_CHIP_H

#include <stdint.h>

#ifndef DSCHED_CHIP_CORES
#define DSCHED_CHIP_CORES 2u
#endif

#if DSCHED_CHIP_CORES > 1
/* SSE-200's CPUID block: the number of the core that reads it. */
static inline unsigned dsched_port_core_id(void)
{
    return *(volatile uint32_t *)(uintptr_t)0x5001F000u;
}
#define dsched_port_core_id dsched_port_core_id
#endif

/* Test only. */
void qemu_clock_set(uint64_t now_us);

#endif
