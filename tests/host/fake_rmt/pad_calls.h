#pragma once
#include <stdint.h>
typedef int gpio_dev_t;
#define GPIO_LL_GET_HW(n) ((gpio_dev_t *)0)
#define PIN_FUNC_GPIO 1
#define GPIO_MATRIX_CONST_ZERO_INPUT 0x3C
static inline void gpio_ll_input_enable(gpio_dev_t *g, uint32_t p) { (void)g; (void)p; }
void gpio_ll_output_disable(gpio_dev_t *g, uint32_t p);
