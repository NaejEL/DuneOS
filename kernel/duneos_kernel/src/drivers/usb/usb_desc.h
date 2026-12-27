#pragma once

#include <stddef.h>
#include <stdint.h>

/*
 * usb_desc.h — what the device says it is: the device, configuration and string descriptors.
 * Pure (no SDK, no TinyUSB): tests/host/test_usb_desc.c compares the bytes with those the
 * boards have always sent, for each combination of classes.
 */

#define USB_DESC_DEVICE_LEN  18
#define USB_EP0_SIZE         64
#define USB_STRING_MAX       31   /* characters of one string descriptor */

/* The function interface, whichever class it is. */
#define USB_ITF_FUNCTION_STRING 5

extern const uint8_t usb_desc_device[USB_DESC_DEVICE_LEN];
extern const uint8_t usb_desc_configuration[];
extern const size_t  usb_desc_configuration_len;

/* The descriptor of string `index`, or NULL: the host then gets a STALL. `serial` is the board's.
 * One static buffer, for the USB task. */
const uint16_t *usb_desc_string(uint8_t index, const char *serial);
