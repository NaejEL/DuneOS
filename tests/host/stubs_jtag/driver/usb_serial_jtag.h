#pragma once
#include <stdbool.h>
#include <stdint.h>

int  usb_serial_jtag_read_bytes(void *buf, uint32_t length, uint32_t ticks_to_wait);
bool usb_serial_jtag_is_driver_installed(void);
