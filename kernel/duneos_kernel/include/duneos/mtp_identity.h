#pragma once

#include <stdint.h>

/* One definition for the USB string descriptors (drv_usb.c) and the MTP
 * DeviceInfo strings (mtp.c): libmtp and gvfs build the device name and its
 * mtp:// URL from the two and need them to agree. */
#define MTP_USB_MANUFACTURER  "DuneOS"
#define MTP_USB_PRODUCT       "DuneOS Storage"
/* Fallback only: a board reports the serial built from its own MAC, so two
 * DuneOS boards on one PC never share one (libmtp and gvfs key a device on it). */
#define MTP_USB_SERIAL        "000001"
#define MTP_USB_SERIAL_SIZE   13

static inline void mtp_usb_serial_from_mac(const uint8_t mac[6], char out[MTP_USB_SERIAL_SIZE])
{
    static const char hex[] = "0123456789ABCDEF";
    for (int i = 0; i < 6; i++) {
        out[2 * i]     = hex[mac[i] >> 4];
        out[2 * i + 1] = hex[mac[i] & 0xF];
    }
    out[12] = '\0';
}
