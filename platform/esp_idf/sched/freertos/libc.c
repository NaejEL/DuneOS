/*
 * libc.c — usleep() where the C library's own (platform/esp_idf/esp_libc/clock.c) would ask the scheduler to wait: before
 * the first task, and in code that cannot wait.
 */
#include "rtos_internal.h"

#include <unistd.h>

#include "esp_rom_sys.h"

int __wrap_usleep(useconds_t us)
{
    if (rtos_before_tasks() || !xPortCanYield()) {
        esp_rom_delay_us(us);
    } else {
        dsched_sleep_us(us);
    }
    return 0;
}
