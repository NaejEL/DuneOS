/* duneos/rtos_flash.h — the flash alone for this core, in an ESP-IDF image on DuneOS's scheduler: the other core waits
 * in internal RAM and the caches are off until rtos_flash_start(). For a driver that can report an error; ESP-IDF's
 * own spi_flash_disable_interrupts_caches_and_other_cpu() has none to return and panics instead. */
#pragma once

#include <stdbool.h>

/* False when the other core has not answered within three seconds: nothing is stopped, and the flash is not to be
 * written. A task calls it, with interrupts on. */
bool rtos_flash_stop(void);
void rtos_flash_start(void);
