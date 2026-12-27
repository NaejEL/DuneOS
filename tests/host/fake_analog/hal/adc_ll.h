#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "hal/adc_types.h"
#define ADC_LL_PWDET_CCT_DEFAULT 4
void adc_ll_pwdet_set_cct(uint32_t cct);
void adc_ll_set_calibration_param(adc_unit_t unit, uint32_t code);
void fake_adc_bus_clock(bool on);
void fake_adc_reset(void);
#define adc_ll_enable_bus_clock(on)  do { (void)__DECLARE_RCC_ATOMIC_ENV; fake_adc_bus_clock(on); } while (0)
#define adc_ll_reset_register()      do { (void)__DECLARE_RCC_ATOMIC_ENV; fake_adc_reset(); } while (0)
