#pragma once
#include <stdbool.h>
#include <stdint.h>
void    temperature_sensor_hal_init(void);
int16_t temperature_sensor_hal_get_degree(bool *range_changed);
