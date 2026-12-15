#pragma once

/* One definition for the USB string descriptors (drv_usb.c) and the MTP
 * DeviceInfo strings (mtp.c): libmtp and gvfs build the device name and its
 * mtp:// URL from the two and need them to agree. */
#define MTP_USB_MANUFACTURER  "DuneOS"
#define MTP_USB_PRODUCT       "DuneOS Storage"
#define MTP_USB_SERIAL        "000001"
