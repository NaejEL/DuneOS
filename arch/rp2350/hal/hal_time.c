#include "rp2350_hal.h"

#include "hardware/regs/addressmap.h"
#include "hardware/regs/timer.h"

uint64_t rp2350_time_us(void)
{
    uint32_t hi = RP2350_REG(TIMER0_BASE + TIMER_TIMERAWH_OFFSET);
    uint32_t lo;
    uint32_t again;
    do {
        lo = RP2350_REG(TIMER0_BASE + TIMER_TIMERAWL_OFFSET);
        again = RP2350_REG(TIMER0_BASE + TIMER_TIMERAWH_OFFSET);
        if (again == hi)
            break;
        hi = again;
    } while (1);
    return ((uint64_t)hi << 32) | lo;
}
