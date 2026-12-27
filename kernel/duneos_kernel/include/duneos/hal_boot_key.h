#pragma once

#include <stdbool.h>

/* The key that sends the chip to its boot ROM, where it shares the flash's chip select and is no GPIO. A look stops
 * both cores for a few microseconds. Task context. */
bool duneos_hal_boot_key_down(void);
