#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "hal/gpio_types.h"
extern unsigned g_gpio_output_disable, g_gpio_func_sel;
#define GPIO_LL_GET_HW(n) (&(gpio_dev_t){0})
static inline void gpio_ll_output_disable(gpio_dev_t *hw, uint32_t n) { (void)hw; (void)n; g_gpio_output_disable++; }
static inline void gpio_ll_set_output_enable_ctrl(gpio_dev_t *hw, uint8_t n, bool a, bool b) { (void)hw; (void)n; (void)a; (void)b; }
static inline void gpio_ll_func_sel(gpio_dev_t *hw, uint8_t n, uint32_t f) { (void)hw; (void)n; (void)f; g_gpio_func_sel++; }
