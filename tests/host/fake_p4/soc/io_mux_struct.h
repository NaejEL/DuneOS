#pragma once
/* The register model of test_usb_pin_raw.c: same field names as the esp32p4 header. */
#include <stdint.h>
typedef struct {
    uint32_t fun_wpd, fun_wpu, fun_ie, mcu_sel;
} io_mux_gpio_t;
typedef struct {
    io_mux_gpio_t gpio[56];
} io_mux_dev_t;
extern io_mux_dev_t IO_MUX;
