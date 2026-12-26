#include "bare_internal.h"

#include "rp2350_hal.h"
#include "tusb.h"

/* USB serial (CDC) on the chip's own USB port. The identity is the pico-sdk's CDC example
 * (2e8a:0009): a public image will need its own. */
#define USB_VID 0x2e8au
#define USB_PID 0x0009u

static const tusb_desc_device_t desc_device = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    .bDeviceClass = TUSB_CLASS_MISC,
    .bDeviceSubClass = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = USB_VID,
    .idProduct = USB_PID,
    .bcdDevice = 0x0100,
    .iManufacturer = 1,
    .iProduct = 2,
    .iSerialNumber = 3,
    .bNumConfigurations = 1,
};

enum { ITF_CDC = 0, ITF_CDC_DATA, ITF_TOTAL };
#define EPNUM_CDC_NOTIF 0x81
#define EPNUM_CDC_OUT 0x02
#define EPNUM_CDC_IN 0x82
#define CONFIG_TOTAL_LEN (TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN)

static const uint8_t desc_configuration[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_TOTAL, 0, CONFIG_TOTAL_LEN, 0x00, 100),
    TUD_CDC_DESCRIPTOR(ITF_CDC, 4, EPNUM_CDC_NOTIF, 8, EPNUM_CDC_OUT, EPNUM_CDC_IN, 64),
};

static const char *const strings[] = {
    (const char[]){ 0x09, 0x04 },
    "DuneOS",
    "DuneOS bare image",
    "000000000001",
    "DuneOS console",
};

const uint8_t *tud_descriptor_device_cb(void)
{
    return (const uint8_t *)&desc_device;
}

const uint8_t *tud_descriptor_configuration_cb(uint8_t index)
{
    (void)index;
    return desc_configuration;
}

const uint16_t *tud_descriptor_string_cb(uint8_t index, uint16_t langid)
{
    static uint16_t utf16[32];
    (void)langid;
    uint8_t len;
    if (index == 0) {
        utf16[1] = 0x0409;
        len = 1;
    } else {
        if (index >= sizeof strings / sizeof strings[0])
            return NULL;
        const char *s = strings[index];
        for (len = 0; len < 31 && s[len]; len++)
            utf16[1 + len] = (uint16_t)s[len];
    }
    utf16[0] = (uint16_t)((TUSB_DESC_STRING << 8) | (2 * len + 2));
    return utf16;
}

uint32_t tusb_time_millis_api(void)
{
    return (uint32_t)(rp2350_time_us() / 1000u);
}

void bare_usb_init(void)
{
    tusb_rhport_init_t init = { .role = TUSB_ROLE_DEVICE, .speed = TUSB_SPEED_AUTO };
    tusb_init(0, &init);
}
