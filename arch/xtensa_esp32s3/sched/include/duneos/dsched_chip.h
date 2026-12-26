/* duneos/dsched_chip.h — what the scheduler port asks of the ESP32-S3 inline: how many cores, and which one this is. */
#ifndef DUNEOS_DSCHED_CHIP_H
#define DUNEOS_DSCHED_CHIP_H

#include <stdint.h>

#ifndef DSCHED_CHIP_CORES
#define DSCHED_CHIP_CORES 2
#endif

/* PRID is 0xCDCD on core 0 and 0xABAB on core 1: bit 13 tells them apart. */
static inline unsigned dsched_port_core_id(void)
{
    uint32_t id;
    __asm__ volatile("rsr.prid %0\n\textui %0, %0, 13, 1" : "=a"(id));
    return id;
}
#define dsched_port_core_id dsched_port_core_id

#endif
