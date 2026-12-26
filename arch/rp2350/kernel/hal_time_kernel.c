#include "duneos/dsched_port.h"
#include "duneos/hal_time.h"

/* The scheduler's own clock (MTIME, 1 us): the two never disagree. */
uint64_t duneos_hal_monotonic_us(void)
{
    return dsched_port_now_us();
}

void duneos_hal_delay_us(uint32_t us)
{
    uint64_t end = dsched_port_now_us() + us + 1u;
    while (dsched_port_now_us() < end) {
    }
}
