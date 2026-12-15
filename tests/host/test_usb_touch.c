/*
 * RESET-01 — the 1200/2400-baud touch trigger, compiled from the shipped
 * kernel source (src/drivers/usb/usb_touch.c). -Werror keeps it free of
 * ESP-IDF, TinyUSB and register access.
 */

#include <stdbool.h>
#include <stdint.h>

#include "duneos/usb_touch.h"
#include "tassert.h"

static duneos_usb_touch_action_t drop_at(uint32_t rate)
{
    duneos_usb_touch_t t;
    duneos_usb_touch_init(&t);
    duneos_usb_touch_line_coding(&t, rate);
    CHECK_INT(duneos_usb_touch_line_state(&t, true, true), DUNEOS_USB_TOUCH_NONE);
    return duneos_usb_touch_line_state(&t, false, true);
}

static void test_triggers(void)
{
    CHECK_INT(drop_at(1200), DUNEOS_USB_TOUCH_DOWNLOAD);
    CHECK_INT(drop_at(2400), DUNEOS_USB_TOUCH_REBOOT);
}

static void test_other_rates(void)
{
    static const uint32_t rates[] = { 115200, 9600, 1199, 1201, 2399, 2401, 0 };
    for (unsigned i = 0; i < sizeof(rates) / sizeof(rates[0]); i++)
        CHECK_INT(drop_at(rates[i]), DUNEOS_USB_TOUCH_NONE);
}

static void test_dtr_stays_high(void)
{
    duneos_usb_touch_t t;
    duneos_usb_touch_init(&t);
    duneos_usb_touch_line_coding(&t, 1200);
    CHECK_INT(duneos_usb_touch_line_state(&t, true, false), DUNEOS_USB_TOUCH_NONE);
    CHECK_INT(duneos_usb_touch_line_state(&t, true, true), DUNEOS_USB_TOUCH_NONE);
}

static void test_fresh_low(void)
{
    duneos_usb_touch_t t;
    duneos_usb_touch_init(&t);
    duneos_usb_touch_line_coding(&t, 1200);
    CHECK_INT(duneos_usb_touch_line_state(&t, false, false), DUNEOS_USB_TOUCH_NONE);
}

static void test_last_rate_counts(void)
{
    duneos_usb_touch_t t;
    duneos_usb_touch_init(&t);
    duneos_usb_touch_line_coding(&t, 1200);
    duneos_usb_touch_line_coding(&t, 115200);
    CHECK_INT(duneos_usb_touch_line_state(&t, true, true), DUNEOS_USB_TOUCH_NONE);
    CHECK_INT(duneos_usb_touch_line_state(&t, false, true), DUNEOS_USB_TOUCH_NONE);
}

static void test_rate_after_drop(void)
{
    duneos_usb_touch_t t;
    duneos_usb_touch_init(&t);
    CHECK_INT(duneos_usb_touch_line_state(&t, true, true), DUNEOS_USB_TOUCH_NONE);
    CHECK_INT(duneos_usb_touch_line_state(&t, false, true), DUNEOS_USB_TOUCH_NONE);
    duneos_usb_touch_line_coding(&t, 1200);
    CHECK_INT(duneos_usb_touch_line_state(&t, false, true), DUNEOS_USB_TOUCH_NONE);
}

static void test_esptool_sequence(void)
{
    duneos_usb_touch_t t;
    duneos_usb_touch_init(&t);
    duneos_usb_touch_line_coding(&t, 115200);
    static const bool seq[][2] = {
        { true, false }, { true, true }, { false, true },
        { false, false }, { true, true }, { false, false },
    };
    for (unsigned i = 0; i < sizeof(seq) / sizeof(seq[0]); i++)
        CHECK_INT(duneos_usb_touch_line_state(&t, seq[i][0], seq[i][1]),
                  DUNEOS_USB_TOUCH_NONE);
}

static void test_second_report_after_drop(void)
{
    duneos_usb_touch_t t;
    duneos_usb_touch_init(&t);
    duneos_usb_touch_line_coding(&t, 1200);
    duneos_usb_touch_line_state(&t, true, true);
    CHECK_INT(duneos_usb_touch_line_state(&t, false, true), DUNEOS_USB_TOUCH_DOWNLOAD);
    CHECK_INT(duneos_usb_touch_line_state(&t, false, true), DUNEOS_USB_TOUCH_NONE);
    CHECK_INT(duneos_usb_touch_line_state(&t, false, false), DUNEOS_USB_TOUCH_NONE);
}

static void test_rts_only(void)
{
    duneos_usb_touch_t t;
    duneos_usb_touch_init(&t);
    duneos_usb_touch_line_coding(&t, 1200);
    CHECK_INT(duneos_usb_touch_line_state(&t, false, true), DUNEOS_USB_TOUCH_NONE);
    CHECK_INT(duneos_usb_touch_line_state(&t, false, false), DUNEOS_USB_TOUCH_NONE);
    CHECK_INT(duneos_usb_touch_line_state(&t, false, true), DUNEOS_USB_TOUCH_NONE);
}

int main(void)
{
    test_triggers();
    test_other_rates();
    test_dtr_stays_high();
    test_fresh_low();
    test_last_rate_counts();
    test_rate_after_drop();
    test_esptool_sequence();
    test_second_report_after_drop();
    test_rts_only();
    return t_report("test_usb_touch");
}
