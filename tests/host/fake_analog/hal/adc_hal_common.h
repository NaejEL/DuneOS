#pragma once
#include "hal/adc_ll.h"
uint32_t adc_hal_self_calibration(adc_unit_t unit, adc_atten_t atten, bool internal_gnd);
