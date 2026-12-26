/*
 * Deep sleep on the RISC-V chips (ADR 067): refused. No RISC-V board declares a wake pin
 * and none has a proven wake source, so the kernel never reaches duneos_hal_sleep_enter();
 * these definitions exist because every architecture must provide the whole of hal_sleep.h.
 */

#include "duneos/hal_sleep.h"

#include <errno.h>
#include <stdlib.h>

int duneos_hal_sleep_arm_pin(int gpio_num, bool active_low)
{
    (void)gpio_num;
    (void)active_low;
    return -ENOTSUP;
}

int duneos_hal_sleep_arm_timer(uint32_t seconds)
{
    (void)seconds;
    return -ENOTSUP;
}

void duneos_hal_sleep_disarm(void)
{
}

void duneos_hal_sleep_enter(void)
{
    abort();
}

duneos_sleep_wake_t duneos_hal_sleep_wake(int *pin)
{
    if (pin)
        *pin = -1;
    return DUNEOS_SLEEP_WAKE_NONE;
}
