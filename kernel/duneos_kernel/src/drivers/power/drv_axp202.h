#pragma once

#include <stdbool.h>

/* The supply of the panel and its backlight (LDO2). Returns 0 or -errno. */
int  drv_axp202_panel_power(bool on);

/* True for the chip's own address on /dev/i2c-0, where userspace may read but not write. */
bool drv_axp202_owns(unsigned i2c_addr);
