/* What this chip has not, or the port does not offer yet: spare RAM regions to hand over, deep sleep. */
#include <errno.h>

#include "duneos/hal_heap_map.h"
#include "duneos/hal_sleep.h"
#include "duneos/sys_backend.h"

void hal_heap_map_init(void) {}

int hal_heap_map_pool(void **base, size_t *size)
{
    (void)base;
    (void)size;
    return -ENOTSUP;
}

uint32_t hal_heap_map_added_caps(uintptr_t start)
{
    (void)start;
    return 0;
}

int hal_heap_map_report(char *buf, size_t cap)
{
    (void)buf;
    (void)cap;
    return 0;
}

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

void duneos_hal_sleep_disarm(void) {}

void duneos_hal_sleep_enter(void)
{
    duneos_sys_restart();
}

duneos_sleep_wake_t duneos_hal_sleep_wake(int *pin)
{
    *pin = -1;
    return DUNEOS_SLEEP_WAKE_NONE;
}
