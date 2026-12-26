/* The chip half of the scheduler port on QEMU's riscv32 `virt` machine, one or two cores. */
#ifndef DUNEOS_DSCHED_CHIP_H
#define DUNEOS_DSCHED_CHIP_H

#include <stdint.h>

#ifndef DSCHED_CHIP_CORES
#define DSCHED_CHIP_CORES 2
#endif

#if DSCHED_CHIP_CORES > 1
static inline unsigned dsched_port_core_id(void)
{
    uint32_t hart;
    __asm__ volatile("csrr %0, mhartid" : "=r"(hart));
    return hart;
}
#define dsched_port_core_id dsched_port_core_id
#endif

/* Test only. */
void qemu_clock_set(uint64_t now_us);

#endif
