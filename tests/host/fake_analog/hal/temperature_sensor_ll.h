#pragma once
#include <stdbool.h>
void fake_tsens_clock(bool on);
void fake_tsens_reset(void);
void temperature_sensor_ll_enable(bool on);
#define temperature_sensor_ll_bus_clk_enable(on) do { (void)__DECLARE_RCC_ATOMIC_ENV; fake_tsens_clock(on); } while (0)
#define temperature_sensor_ll_reset_module()     do { (void)__DECLARE_RCC_ATOMIC_ENV; fake_tsens_reset(); } while (0)
