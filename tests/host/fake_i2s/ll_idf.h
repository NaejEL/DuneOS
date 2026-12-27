#pragma once
/* The stand-in of the thin layer for test_hal_ll_i2s.c. */
#include <stdbool.h>
#include <stdint.h>
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_INTR_FLAG_LOWMED 14
typedef void *intr_handle_t;
#define LL_PERIPH_ATOMIC() for (int once_ = 1; once_; once_ = 0)
bool     ll_clk_src_enable(int src);
void     ll_clk_src_disable(int src);
uint32_t ll_clk_src_hz(int src, bool exact);
esp_err_t ll_intr_alloc(int source, int flags, void (*handler)(void *), void *arg, intr_handle_t *out);
esp_err_t ll_intr_free(intr_handle_t h);
void     ll_gpio_route_out(int gpio, uint32_t sig);
void     ll_gpio_release(int gpio);
typedef int gpio_dev_t;
#define GPIO_LL_GET_HW(n) ((gpio_dev_t *)0)
#define PIN_FUNC_GPIO 1
static inline void ll_pad_func_sel(gpio_dev_t *g, uint8_t p, uint32_t f) { (void)g; (void)p; (void)f; }
static inline void gpio_ll_input_enable(gpio_dev_t *g, uint32_t p) { (void)g; (void)p; }
static inline void ll_pad_matrix_in(int gpio, uint32_t sig) { (void)gpio; (void)sig; }
