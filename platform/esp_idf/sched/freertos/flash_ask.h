/*
 * flash_ask.h — how long a core that wants to use the flash alone waits for the other one to stop. The chip's answer
 * comes within a hundred microseconds. It does not come while the other core waits masked for this one to switch, so a
 * wait ends, lets this core switch, and starts again twice as long; an emulator on a busy PC needs up to 20 ms.
 */
#pragma once

#include <stdint.h>

#define FLASH_ASK_US       200u
#define FLASH_ASK_MAX_US   20000u
/* Under the task watchdog's 5 s, so that the fault bears this name. A core that masks its interrupts for 300 ms has
 * already met the interrupt watchdog. */
#define FLASH_ASK_TOTAL_US 3000000u

/* The next wait, after one of `last` microseconds (0: the first) and `spent` in all. 0: the other core is lost. */
static inline uint32_t flash_ask_next(uint32_t last, uint32_t spent)
{
    if (spent >= FLASH_ASK_TOTAL_US) {
        return 0u;
    }
    const uint32_t next = last == 0u ? FLASH_ASK_US : 2u * last;
    return next < FLASH_ASK_MAX_US ? next : FLASH_ASK_MAX_US;
}
