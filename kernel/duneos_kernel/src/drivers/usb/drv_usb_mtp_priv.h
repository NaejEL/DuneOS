#pragma once

#include "tusb.h"

/* Still Image class (6), subclass 1, protocol 1: what Windows, gvfs/libmtp and
 * Android File Transfer match on. Bulk OUT, bulk IN, interrupt IN for events. */
#define DRV_USB_MTP_TASK_STACK  8192

#define DRV_USB_MTP_DESC_LEN (9 + 7 + 7 + 7)

#define DRV_USB_MTP_DESCRIPTOR(_itf, _str, _ep_out, _ep_in, _ep_evt)               \
    9, TUSB_DESC_INTERFACE, _itf, 0, 3, 6, 1, 1, _str,                             \
    7, TUSB_DESC_ENDPOINT, _ep_out, TUSB_XFER_BULK, U16_TO_U8S_LE(64), 0,          \
    7, TUSB_DESC_ENDPOINT, _ep_in, TUSB_XFER_BULK, U16_TO_U8S_LE(64), 0,           \
    7, TUSB_DESC_ENDPOINT, _ep_evt, TUSB_XFER_INTERRUPT, U16_TO_U8S_LE(28), 6

/* The USB serial string descriptor: the chip MAC, one per board. */
const char *drv_usb_serial(void);
