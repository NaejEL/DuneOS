#pragma once

#include "duneos/hal_adc.h"

/* The battery driver's open channel, NULL when its init failed. */
duneos_hal_adc_t *drv_battery_adc_handle(void);
