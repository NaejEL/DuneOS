#pragma once

/*
 * The pad calls of the HAL files, in one place. ESP-IDF's gpio_ll_func_sel() and
 * gpio_ll_pullup_dis() assume the ESP32-P4's default PHY wiring: on GPIO24 to
 * 27 they also write the pad-enable and pull bits of a USB controller. With the PHYs swapped, as on
 * the Guition, that is the other controller, and a pad-enable cut of a few microseconds is a bus
 * reset on the OTG port. When duneos_hal_usb_pin_shared() says a pad is one of those, these calls
 * write the IO MUX field and nothing else; on every other pad and every other chip they make the
 * writes of ESP-IDF's driver (gpio_hal.c), in its order. No HAL file names the raw functions (test_hal_ll_confinement.py).
 */

#include <stdbool.h>
#include <stdint.h>

#include "sdkconfig.h"

#include "duneos/hal_usb.h"
#include "esp_rom_gpio.h"
#include "hal/gpio_ll.h"

static inline __attribute__((always_inline)) void ll_pad_mcu_sel_only(int gpio, uint32_t func)
{
#if CONFIG_IDF_TARGET_ESP32P4
    IO_MUX.gpio[gpio].mcu_sel = func;
#else
    gpio_ll_func_sel(GPIO_LL_GET_HW(0), (uint8_t)gpio, func);
#endif
}

static inline __attribute__((always_inline)) void ll_pad_func_sel(gpio_dev_t *g, uint8_t gpio, uint32_t func)
{
    if (duneos_hal_usb_pin_shared(gpio))
        ll_pad_mcu_sel_only(gpio, func);
    else
        gpio_ll_func_sel(g, gpio, func);
}

static inline __attribute__((always_inline)) void ll_pad_pullup_dis(gpio_dev_t *g, uint32_t gpio)
{
    if (duneos_hal_usb_pin_shared(gpio)) {
#if CONFIG_IDF_TARGET_ESP32P4
        IO_MUX.gpio[gpio].fun_wpu = 0;
#endif
    } else {
        gpio_ll_pullup_dis(g, gpio);
    }
}

/* Function GPIO, then the signal on the output, the output enabled last. The ROM's call also sets the
 * pad's own output enable, and it writes no USB bit; on a shared pad the enable is left to the signal. */
static inline __attribute__((always_inline)) void ll_pad_matrix_out_inv(int gpio, uint32_t signal_idx, bool inverted,
                                                                        bool enable_inverted)
{
    if (duneos_hal_usb_pin_shared(gpio)) {
        gpio_dev_t *g = GPIO_LL_GET_HW(0);
        ll_pad_mcu_sel_only(gpio, PIN_FUNC_GPIO);
        gpio_ll_set_output_signal_matrix_source(g, (uint32_t)gpio, signal_idx, inverted);
        gpio_ll_set_output_enable_ctrl(g, (uint8_t)gpio, true, enable_inverted);
    } else {
        gpio_ll_func_sel(GPIO_LL_GET_HW(0), (uint8_t)gpio, PIN_FUNC_GPIO);
        esp_rom_gpio_connect_out_signal((uint32_t)gpio, signal_idx, inverted, enable_inverted);
    }
}

static inline __attribute__((always_inline)) void ll_pad_matrix_out(int gpio, uint32_t signal_idx)
{
    ll_pad_matrix_out_inv(gpio, signal_idx, false, false);
}

/* A pad to its peripheral without the matrix: the peripheral drives the output enable. */
static inline __attribute__((always_inline)) void ll_pad_iomux_out(int gpio, int func)
{
    ll_pad_func_sel(GPIO_LL_GET_HW(0), (uint8_t)gpio, (uint32_t)func);
}

static inline __attribute__((always_inline)) void ll_pad_iomux_in(int gpio, int func, uint32_t signal_idx)
{
    gpio_dev_t *g = GPIO_LL_GET_HW(0);
    gpio_ll_set_input_signal_from(g, signal_idx, false);
    gpio_ll_input_enable(g, (uint32_t)gpio);
    ll_pad_func_sel(g, (uint8_t)gpio, (uint32_t)func);
}

/* A pad's level, or one of the matrix's two constants (GPIO_MATRIX_CONST_ZERO_INPUT, _ONE_INPUT), to
 * a peripheral's input signal. It touches no pad register, so no USB bit either. */
static inline __attribute__((always_inline)) void ll_pad_matrix_in(int gpio, uint32_t signal_idx)
{
    gpio_ll_set_input_signal_matrix_source(GPIO_LL_GET_HW(0), signal_idx, (uint32_t)gpio, false);
}

/* A pad made readable, then its level to a peripheral's input signal. */
static inline __attribute__((always_inline)) void ll_pad_signal_in(int gpio, uint32_t signal_idx)
{
    gpio_ll_input_enable(GPIO_LL_GET_HW(0), (uint32_t)gpio);
    ll_pad_matrix_in(gpio, signal_idx);
}
