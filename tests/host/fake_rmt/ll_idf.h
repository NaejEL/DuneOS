#pragma once
/* The stand-in of the thin layer for test_hal_ll_rmt.c. */
#include <stdbool.h>
#include <stdint.h>
#include "duneos/osal.h"
#include "hal/gpio_ll.h"

typedef int esp_err_t;
#define ESP_OK          0
#define ESP_ERR_NO_MEM  0x101
#define ESP_INTR_FLAG_LEVEL1 1
#define ESP_INTR_FLAG_SHARED 2
#define RMT_CLK_SRC_DEFAULT 4
typedef void *intr_handle_t;
#define LL_PERIPH_ATOMIC() for (int once_ = 1; once_; once_ = 0)
bool     ll_clk_src_enable(int src);
void     ll_clk_src_disable(int src);
uint32_t ll_clk_src_hz(int src, bool exact);
esp_err_t ll_intr_alloc(int source, int flags, void (*handler)(void *), void *arg, intr_handle_t *out);
esp_err_t ll_intr_free(intr_handle_t h);
void     ll_gpio_route_out(int gpio, uint32_t sig);
void     ll_gpio_release(int gpio);
void     ll_pad_func_sel(gpio_dev_t *g, uint8_t gpio, uint32_t func);
void     ll_pad_matrix_in(int gpio, uint32_t sig);
