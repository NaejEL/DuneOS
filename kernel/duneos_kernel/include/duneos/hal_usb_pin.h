#pragma once
/* Lot 4 replaced this file by arch/xtensa_esp32s3/hal/ll_pad.h; nothing references it and it goes at the next clean-up. */
/*
 * The connector's pads (ESP32-P4 GPIO24-27) configured without any ESP-IDF pin function: see
 * hal_usb.h and usb_boot_mode.h, capability 5. Plain IO MUX / GPIO matrix / output-enable writes,
 * none of them touches a USB controller's pad bit.
 */
#include <stdbool.h>
#include <stdint.h>

/* pull: 0 none, 1 up, 2 down */
void duneos_hal_usb_pin_raw_input(int gpio, int pull);
void duneos_hal_usb_pin_raw_output(int gpio);
void duneos_hal_usb_pin_raw_pull(int gpio, int pull);
/* Back to a plain GPIO: no peripheral signal on the output, input with the given pull. */
void duneos_hal_usb_pin_raw_release(int gpio, int pull);
void duneos_hal_usb_pin_raw_out_signal(int gpio, uint32_t signal);
void duneos_hal_usb_pin_raw_in_signal(int gpio, uint32_t signal);
/* The input signal reads a constant one again (what uart_release_pin() does on close). */
void duneos_hal_usb_pin_raw_in_signal_detach(uint32_t signal);
