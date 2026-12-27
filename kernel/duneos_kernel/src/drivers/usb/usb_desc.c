#include "usb_desc.h"

#include "duneos/mtp_identity.h"

#define LE16(v)  (uint8_t)((v) & 0xFFu), (uint8_t)((v) >> 8)

enum { DESC_DEVICE = 1, DESC_CONFIG = 2, DESC_STRING = 3, DESC_INTERFACE = 4, DESC_ENDPOINT = 5,
       DESC_ASSOCIATION = 11, DESC_CS_INTERFACE = 0x24 };
enum { XFER_BULK = 2, XFER_INTERRUPT = 3 };

/* 303a is Espressif's vendor number, 4dae DuneOS's product number under it. */
const uint8_t usb_desc_device[USB_DESC_DEVICE_LEN] = {
    18, DESC_DEVICE, LE16(0x0200),
    0xEF, 2, 1,                       /* miscellaneous, common, interface association */
    USB_EP0_SIZE, LE16(0x303A), LE16(0x4DAE), LE16(0x0100),
    1, 2, 3,                          /* manufacturer, product, serial */
    1,
};

#define ENDPOINT(addr, type, size, interval) \
    7, DESC_ENDPOINT, (addr), (type), LE16(size), (interval)

#ifdef CONFIG_DUNEOS_DRV_USB_CDC
/* Interfaces 0 and 1. The notification endpoint is polled every millisecond, and never answers. */
#define CDC_ITFS 2
#define CDC_LEN  66
#define CDC_DESCRIPTOR \
    8, DESC_ASSOCIATION, 0, 2, 2, 2, 0, 0, \
    9, DESC_INTERFACE, 0, 0, 1, 2, 2, 0, 4, \
    5, DESC_CS_INTERFACE, 0x00, LE16(0x0120), \
    5, DESC_CS_INTERFACE, 0x01, 0, 1, \
    4, DESC_CS_INTERFACE, 0x02, 6,    /* line requests and break */ \
    5, DESC_CS_INTERFACE, 0x06, 0, 1, \
    ENDPOINT(0x81, XFER_INTERRUPT, 8, 1), \
    9, DESC_INTERFACE, 1, 0, 2, 0x0A, 0, 0, 0, \
    ENDPOINT(0x02, XFER_BULK, 64, 0), \
    ENDPOINT(0x82, XFER_BULK, 64, 0),
#define FUNCTION_EP 3
#else
#define CDC_ITFS 0
#define CDC_LEN  0
#define CDC_DESCRIPTOR
#define FUNCTION_EP 1
#endif

#if defined(CONFIG_DUNEOS_DRV_USB_MTP)
/* Still image class: what Windows, gvfs/libmtp and Android File Transfer match on. */
#define FUNCTION_NAME "DuneOS MTP"
#define FUNCTION_ITFS 1
#define FUNCTION_LEN  30
#define FUNCTION_DESCRIPTOR \
    9, DESC_INTERFACE, CDC_ITFS, 0, 3, 6, 1, 1, USB_ITF_FUNCTION_STRING, \
    ENDPOINT(FUNCTION_EP, XFER_BULK, 64, 0), \
    ENDPOINT(0x80 | FUNCTION_EP, XFER_BULK, 64, 0), \
    ENDPOINT(0x80 | (FUNCTION_EP + 1), XFER_INTERRUPT, 28, 6),
#elif defined(CONFIG_DUNEOS_DRV_USB_MSC)
#define FUNCTION_NAME "DuneOS MSC"
#define FUNCTION_ITFS 1
#define FUNCTION_LEN  23
#define FUNCTION_DESCRIPTOR \
    9, DESC_INTERFACE, CDC_ITFS, 0, 2, 8, 6, 0x50, USB_ITF_FUNCTION_STRING, \
    ENDPOINT(FUNCTION_EP, XFER_BULK, 64, 0), \
    ENDPOINT(0x80 | FUNCTION_EP, XFER_BULK, 64, 0),
#else
#define FUNCTION_NAME "DuneOS MSC"
#define FUNCTION_ITFS 0
#define FUNCTION_LEN  0
#define FUNCTION_DESCRIPTOR
#endif

#define CONFIG_LEN (9 + CDC_LEN + FUNCTION_LEN)

const uint8_t usb_desc_configuration[] = {
    9, DESC_CONFIG, LE16(CONFIG_LEN), CDC_ITFS + FUNCTION_ITFS, 1, 0,
    0x80 | 0x20,                      /* remote wake-up */
    100 / 2,                          /* mA / 2 */
    CDC_DESCRIPTOR
    FUNCTION_DESCRIPTOR
};
const size_t usb_desc_configuration_len = sizeof(usb_desc_configuration);
_Static_assert(sizeof(usb_desc_configuration) == CONFIG_LEN, "wTotalLength is the length of the descriptor");

const uint16_t *usb_desc_string(uint8_t index, const char *serial)
{
    static uint16_t utf16[1 + USB_STRING_MAX];
    const char *const names[] = {
        NULL, MTP_USB_MANUFACTURER, MTP_USB_PRODUCT, serial, "DuneOS CDC", FUNCTION_NAME,
    };
    unsigned n = 0;

    if (index == 0) {
        utf16[++n] = 0x0409;          /* English (United States), the one language */
    } else {
        if (index >= sizeof(names) / sizeof(names[0])) return NULL;
        for (const char *s = names[index]; *s && n < USB_STRING_MAX; s++) utf16[++n] = (uint8_t)*s;
    }
    utf16[0] = (uint16_t)(DESC_STRING << 8 | (2u * n + 2u));
    return utf16;
}
