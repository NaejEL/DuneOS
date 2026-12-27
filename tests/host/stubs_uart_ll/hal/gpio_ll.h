#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "hal/gpio_types.h"
/* g_iomux_out, g_iomux_in: pads given to a peripheral past the matrix; g_matrix_in: inputs through it. */
extern unsigned g_gpio_output_disable, g_gpio_func_sel, g_usb_bit_writes, g_iomux_out, g_iomux_in, g_matrix_in;
#define GPIO_LL_GET_HW(n) (&(gpio_dev_t){0})
#define PIN_FUNC_GPIO 1
typedef struct { struct { uint32_t mcu_sel; uint32_t fun_wpu; } gpio[64]; } io_mux_dev_t;
extern io_mux_dev_t g_io_mux;
#define IO_MUX g_io_mux

/* ESP-IDF's gpio_ll_func_sel() and gpio_ll_pullup_dis() (esp32p4) write a USB controller's pad
 * bits when the pad is GPIO24 to 27; the stub counts those writes. */
static inline void usb_bit_model(uint32_t n) { if (n >= 24 && n <= 27) g_usb_bit_writes++; }
/* The order of the writes, one letter each, for the tests that pin a sequence. */
static char g_ops[64] __attribute__((unused));
static int g_nops __attribute__((unused));
static inline void op(char c) { if (g_nops < 63) g_ops[g_nops++] = c; }
static inline void gpio_ll_output_disable(gpio_dev_t *hw, uint32_t n) { (void)hw; (void)n; g_gpio_output_disable++; }
static inline void gpio_ll_set_output_enable_ctrl(gpio_dev_t *hw, uint8_t n, bool a, bool b) { (void)hw; (void)n; (void)a; (void)b; op('E'); }
static inline void gpio_ll_func_sel(gpio_dev_t *hw, uint8_t n, uint32_t f) { (void)hw; g_gpio_func_sel++; if (f != PIN_FUNC_GPIO) g_iomux_out++; usb_bit_model(n); op('F'); }
static inline void gpio_ll_pullup_dis(gpio_dev_t *hw, uint32_t n) { (void)hw; usb_bit_model(n); op('P'); }
static inline void gpio_ll_set_input_signal_matrix_source(gpio_dev_t *hw, uint32_t s, uint32_t n, bool i) { (void)hw; (void)n; (void)s; (void)i; g_matrix_in += n < 0x30; op('N'); }
static inline void gpio_ll_set_output_signal_matrix_source(gpio_dev_t *hw, uint32_t n, uint32_t s, bool i) { (void)hw; (void)n; (void)s; (void)i; op('S'); }
static inline void gpio_ll_set_input_signal_from(gpio_dev_t *hw, uint32_t s, bool m) { (void)hw; (void)s; (void)m; g_iomux_in++; g_iomux_out--; op('G'); }
/* 'j' when the pad already left the GPIO function: an input is made readable before that. */
static inline void gpio_ll_input_enable(gpio_dev_t *hw, uint32_t n) { (void)hw; op(g_io_mux.gpio[n].mcu_sel ? 'j' : 'I'); }
