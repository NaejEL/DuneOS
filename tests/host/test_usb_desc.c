/*
 * usb_desc.c, built once per combination of classes (USB_CASE), against the bytes the boards sent
 * before DuneOS glued TinyUSB itself. CDC + MTP and the device descriptor were read from the
 * CardPuter's kernel ELF of 2026-12-26; the four others come from the same macros of the TinyUSB
 * copy that kernel was built with (0.19.0~3).
 */
#include "usb_desc.h"
#include "tassert.h"

#define CASE_CDC_MTP 1
#define CASE_MTP     2
#define CASE_CDC_MSC 3
#define CASE_MSC     4
#define CASE_CDC     5

#define CDC "080b0002020200000904000001020200040524002001052401000104240206052406000107058103080001" \
            "09040100020a0000000705020240000007058202400000"

static const char *const s_golden =
#if USB_CASE == CASE_CDC_MTP
    "09026900030100a032" CDC "0904020003060101050705030240000007058302400000070584031c0006";
#define FUNCTION "DuneOS MTP"
#elif USB_CASE == CASE_MTP
    "09022700010100a032" "0904000003060101050705010240000007058102400000070582031c0006";
#define FUNCTION "DuneOS MTP"
#elif USB_CASE == CASE_CDC_MSC
    "09026200030100a032" CDC "0904020002080650050705030240000007058302400000";
#define FUNCTION "DuneOS MSC"
#elif USB_CASE == CASE_MSC
    "09022000010100a032" "0904000002080650050705010240000007058102400000";
#define FUNCTION "DuneOS MSC"
#else
    "09024b00020100a032" CDC;
#define FUNCTION "DuneOS MSC"
#endif

static const char *hex(const uint8_t *p, size_t n)
{
    static char out[512];
    for (size_t i = 0; i < n; i++) snprintf(out + 2 * i, 3, "%02x", p[i]);
    return out;
}

static void check_string(uint8_t index, const char *want)
{
    const uint16_t *d = usb_desc_string(index, "A1B2C3D4E5F6");
    CHECK(d != NULL);
    if (!d) return;
    size_t n = strlen(want);
    CHECK_INT(d[0], 0x0300 | (2 * n + 2));
    for (size_t i = 0; i < n; i++) CHECK_INT(d[1 + i], want[i]);
}

int main(void)
{
    CHECK_STR(hex(usb_desc_device, USB_DESC_DEVICE_LEN), "12010002ef0201403a30ae4d000101020301");
    CHECK_INT(usb_desc_configuration_len, strlen(s_golden) / 2);
    CHECK_STR(hex(usb_desc_configuration, usb_desc_configuration_len), s_golden);

    const uint16_t *lang = usb_desc_string(0, "");
    CHECK_INT(lang[0], 0x0304);
    CHECK_INT(lang[1], 0x0409);
    check_string(1, "DuneOS");
    check_string(2, "DuneOS Storage");
    check_string(3, "A1B2C3D4E5F6");
    check_string(4, "DuneOS CDC");
    check_string(USB_ITF_FUNCTION_STRING, FUNCTION);
    CHECK(usb_desc_string(6, "") == NULL);
    CHECK(usb_desc_string(0xEE, "") == NULL);

    /* A long string is cut at what the buffer and one descriptor hold. */
    const uint16_t *cut = usb_desc_string(3, "0123456789012345678901234567890123456789");
    CHECK_INT(cut[0], 0x0300 | (2 * USB_STRING_MAX + 2));
    return t_report("test_usb_desc");
}
