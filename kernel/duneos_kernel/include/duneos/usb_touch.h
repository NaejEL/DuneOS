#pragma once

#include <stdbool.h>
#include <stdint.h>

/*
 * usb_touch.h — RESET-01: the PC-side recovery trigger of a native-USB board.
 *
 * Pure: no ESP-IDF, no TinyUSB, no register access, so tests/host/test_usb_touch.c
 * compiles the shipped usb_touch.c with gcc. The kernel wires it to the CDC
 * callbacks in the TinyUSB task (drv_usb.c, drv_usb_cdc.c).
 *
 * Trigger: a DTR falling edge while the last line-coding rate is exactly
 * DUNEOS_USB_TOUCH_RATE_DOWNLOAD (download mode) or DUNEOS_USB_TOUCH_RATE_REBOOT
 * (plain reboot). Any other rate, a coding change alone, a rate set after the
 * drop and RTS changes never fire. esptool and terminals run at other rates.
 */

#define DUNEOS_USB_TOUCH_RATE_DOWNLOAD  1200u
#define DUNEOS_USB_TOUCH_RATE_REBOOT    2400u

typedef enum {
    DUNEOS_USB_TOUCH_NONE = 0,
    DUNEOS_USB_TOUCH_DOWNLOAD,
    DUNEOS_USB_TOUCH_REBOOT,
} duneos_usb_touch_action_t;

typedef struct {
    uint32_t rate;
    bool     dtr;
} duneos_usb_touch_t;

void duneos_usb_touch_init(duneos_usb_touch_t *t);

void duneos_usb_touch_line_coding(duneos_usb_touch_t *t, uint32_t rate);

duneos_usb_touch_action_t duneos_usb_touch_line_state(duneos_usb_touch_t *t,
                                                      bool dtr, bool rts);
