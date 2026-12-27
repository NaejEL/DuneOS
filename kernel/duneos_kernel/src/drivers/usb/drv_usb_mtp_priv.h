#pragma once

#include "tusb.h"

#define DRV_USB_MTP_TASK_STACK  8192

/* The interface and its three endpoints (usb_desc.c). */
#define DRV_USB_MTP_DESC_LEN (9 + 7 + 7 + 7)

/* The USB serial string descriptor: the chip MAC, one per board. */
const char *drv_usb_serial(void);
