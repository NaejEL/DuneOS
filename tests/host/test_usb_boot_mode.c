/*
 * SPEC-usb-01 — the pure download-bit / USB-mode-flag logic, compiled from the
 * shipped kernel source (src/drivers/usb/usb_boot_mode.c) and header. -Werror
 * here is what keeps that logic free of ESP-IDF, FreeRTOS and any register
 * access, so the kernel wrappers in drv_usb.c are the only target-only code.
 *
 * Covers AC1 (download sequence ordering), AC3 (reboot arg dispatch), AC4
 * (early-boot bring-up decision), AC5 (one-shot consume), AC6 (usbmode
 * arg->flag mapping and the no-write path).
 */

#include <stdint.h>
#include <stdbool.h>

#include "duneos/usb_boot_mode.h"
#include "tassert.h"

/* ----- AC1: download-mode entry sets the bit BEFORE the reset hook -------- */

static uint32_t  g_reset_snapshot;   /* OPTION1 value as seen by the reset hook */
static int       g_reset_calls;
static uint32_t *g_reset_target;

static void mock_reset(void)
{
    g_reset_calls++;
    g_reset_snapshot = *g_reset_target;   /* capture the register at reset time */
}

static void test_download(void)
{
    uint32_t option1 = 0;
    g_reset_calls = 0; g_reset_snapshot = 0; g_reset_target = &option1;

    duneos_download_perform(&option1, mock_reset);

    CHECK_INT(g_reset_calls, 1);
    /* The bit must already be set in the register the reset hook observed. */
    CHECK(g_reset_snapshot & DUNEOS_RTC_FORCE_DOWNLOAD_BOOT);
    CHECK(option1 & DUNEOS_RTC_FORCE_DOWNLOAD_BOOT);

    /* Idempotent / non-destructive to unrelated bits. */
    uint32_t pre = 0xA5A5A5A4u;   /* bit 0 clear, other bits set */
    g_reset_target = &pre;
    duneos_download_perform(&pre, mock_reset);
    CHECK_INT(pre, 0xA5A5A5A5u);
}

/* ----- AC4: the early-boot bring-up decision ----------------------------- */

static void test_bringup_decision(void)
{
    /* No flag (power-on default, register zeroed) -> mode A, bring up TinyUSB. */
    CHECK(duneos_usb_boot_bringup(0));
    CHECK_INT(duneos_usb_boot_mode(0), DUNEOS_USB_BOOT_MODE_A);

    /* A valid mode-B flag -> skip TinyUSB. */
    uint32_t b = duneos_usb_boot_encode(DUNEOS_USB_BOOT_MODE_B);
    CHECK(duneos_usb_boot_flag_valid(b));
    CHECK_INT(duneos_usb_boot_mode(b), DUNEOS_USB_BOOT_MODE_B);
    CHECK(!duneos_usb_boot_bringup(b));

    /* A valid mode-A flag -> bring up TinyUSB. */
    uint32_t a = duneos_usb_boot_encode(DUNEOS_USB_BOOT_MODE_A);
    CHECK(duneos_usb_boot_flag_valid(a));
    CHECK(duneos_usb_boot_bringup(a));

    /* Right mode bits but wrong/absent magic -> ignored, defaults to mode A. */
    CHECK(!duneos_usb_boot_flag_valid(DUNEOS_USB_BOOT_MODE_B));
    CHECK(duneos_usb_boot_bringup(DUNEOS_USB_BOOT_MODE_B));
    CHECK(duneos_usb_boot_bringup(0xDEADBEEFu));
}

/* ----- AC5: the flag is one-shot (cleared on read) ----------------------- */

static void test_one_shot(void)
{
    uint32_t reg = duneos_usb_boot_encode(DUNEOS_USB_BOOT_MODE_B);
    uint32_t writeback = 0xFFFFFFFFu;

    int mode = duneos_usb_boot_consume(reg, &writeback);
    CHECK_INT(mode, DUNEOS_USB_BOOT_MODE_B);   /* this boot honours mode B */
    CHECK_INT(writeback, 0);                   /* register cleared */

    /* After consume, the decision function resolves to mode A again. */
    CHECK_INT(duneos_usb_boot_mode(writeback), DUNEOS_USB_BOOT_MODE_A);
    CHECK(duneos_usb_boot_bringup(writeback));

    /* Consuming a cold (zeroed) register already yields mode A. */
    uint32_t wb2 = 7;
    CHECK_INT(duneos_usb_boot_consume(0, &wb2), DUNEOS_USB_BOOT_MODE_A);
    CHECK_INT(wb2, 0);
}

/* ----- AC3: reboot argument dispatch ------------------------------------- */

static void test_reboot_arg(void)
{
    char *dl[]   = { (char *)"reboot", (char *)"download" };
    char *bare[] = { (char *)"reboot" };
    char *other[]= { (char *)"reboot", (char *)"now" };

    CHECK(duneos_reboot_arg_is_download(2, dl));
    CHECK(!duneos_reboot_arg_is_download(1, bare));
    CHECK(!duneos_reboot_arg_is_download(2, other));
    CHECK(!duneos_reboot_arg_is_download(0, bare));
}

/* ----- AC6: usbmode arg -> flag mapping, and no-write on a bad arg -------- */

static void test_usbmode_arg(void)
{
    int mode;

    mode = -1;
    CHECK(duneos_usbmode_parse_arg("jtag", &mode));
    CHECK_INT(mode, DUNEOS_USB_BOOT_MODE_B);
    CHECK_INT(duneos_usb_boot_encode(mode),
              DUNEOS_USB_BOOT_MAGIC | DUNEOS_USB_BOOT_MODE_B);

    mode = -1;
    CHECK(duneos_usbmode_parse_arg("otg", &mode));
    CHECK_INT(mode, DUNEOS_USB_BOOT_MODE_A);
    CHECK_INT(duneos_usb_boot_encode(mode),
              DUNEOS_USB_BOOT_MAGIC | DUNEOS_USB_BOOT_MODE_A);

    /* Unknown / missing / empty args: parser rejects -> the command writes
     * nothing and prints usage. mode must be left untouched. */
    mode = 0x55;
    CHECK(!duneos_usbmode_parse_arg("JTAG", &mode));   /* case-sensitive */
    CHECK_INT(mode, 0x55);
    CHECK(!duneos_usbmode_parse_arg("", &mode));
    CHECK_INT(mode, 0x55);
    CHECK(!duneos_usbmode_parse_arg("download", &mode));
    CHECK(!duneos_usbmode_parse_arg(0, &mode));
}

/* ----- PORT-P4-11: the P4's own register, mask and guards ---------------- */

static void test_p4_download_mask(void)
{
    uint32_t sys_ctrl = 0x00000003u;
    g_reset_calls = 0; g_reset_snapshot = 0; g_reset_target = &sys_ctrl;

    duneos_download_perform_mask(&sys_ctrl, DUNEOS_P4_FORCE_DOWNLOAD_BOOT, mock_reset);

    CHECK_INT(g_reset_calls, 1);
    CHECK_INT(DUNEOS_P4_FORCE_DOWNLOAD_BOOT, 4);
    CHECK_INT(g_reset_snapshot, 0x00000007u);
    CHECK_INT(sys_ctrl, 0x00000007u);
    CHECK(!(DUNEOS_P4_FORCE_DOWNLOAD_BOOT & DUNEOS_RTC_FORCE_DOWNLOAD_BOOT));
}

#ifndef DUNEOS_USB_BOOT_REASONS
/* The ESP32-S3 configuration: the whole half-word is the mode, as it was before the P4 kept a
 * reason in bits 8-15. */
static void test_s3_mode_flag(void)
{
    CHECK_INT(DUNEOS_USB_BOOT_MODE_MASK, 0x0000FFFFu);
    CHECK_INT(duneos_usb_boot_mode(0), DUNEOS_USB_BOOT_MODE_A);
    CHECK_INT(duneos_usb_boot_encode(DUNEOS_USB_BOOT_MODE_B), 0x55B00001u);
    CHECK_INT(duneos_usb_boot_mode(duneos_usb_boot_encode(DUNEOS_USB_BOOT_MODE_B)),
              DUNEOS_USB_BOOT_MODE_B);
    CHECK_INT(duneos_usb_boot_mode(DUNEOS_USB_BOOT_MAGIC | 0x0100u), DUNEOS_USB_BOOT_MODE_A);
}
#else
static void test_p4_mode_flag(void)
{
    uint32_t store11 = 0;
    CHECK_INT(duneos_usb_boot_mode(store11), DUNEOS_USB_BOOT_MODE_A);
    CHECK(duneos_usb_boot_bringup(store11));

    store11 = duneos_usb_boot_encode_reason(DUNEOS_USB_BOOT_MODE_B,
                                            DUNEOS_USB_REASON_CRASH_GUARD);
    CHECK_INT(duneos_usb_boot_mode(store11), DUNEOS_USB_BOOT_MODE_B);
    CHECK_INT(duneos_usb_boot_reason(store11), DUNEOS_USB_REASON_CRASH_GUARD);

    uint32_t wb = 9;
    CHECK_INT(duneos_usb_boot_consume(store11, &wb), DUNEOS_USB_BOOT_MODE_B);
    CHECK_INT(wb, 0);
    CHECK_INT(duneos_usb_boot_reason(duneos_usb_boot_encode(DUNEOS_USB_BOOT_MODE_B)),
              DUNEOS_USB_REASON_USER);
}
#endif

static void test_crash_guard(void)
{
    uint32_t reg = 0, wb;

    CHECK_INT(duneos_usb_guard_boot(reg, &wb), DUNEOS_USB_BOOT_MODE_A);
    reg = duneos_usb_guard_arm(wb);

    CHECK_INT(duneos_usb_guard_boot(reg, &wb), DUNEOS_USB_BOOT_MODE_A);
    reg = duneos_usb_guard_arm(wb);

    CHECK_INT(duneos_usb_guard_boot(reg, &wb), DUNEOS_USB_BOOT_MODE_B);
    CHECK_INT(wb, 0);
    CHECK_INT(duneos_usb_guard_boot(wb, &wb), DUNEOS_USB_BOOT_MODE_A);

    reg = duneos_usb_guard_arm(0);
    duneos_usb_guard_boot(reg, &wb);
    reg = duneos_usb_guard_clear();
    CHECK_INT(duneos_usb_guard_boot(reg, &wb), DUNEOS_USB_BOOT_MODE_A);
    reg = duneos_usb_guard_arm(wb);
    CHECK_INT(duneos_usb_guard_boot(reg, &wb), DUNEOS_USB_BOOT_MODE_A);

    reg = duneos_usb_guard_arm(0);
    duneos_usb_guard_boot(reg, &wb);
    reg = duneos_usb_guard_arm(wb);
    reg = duneos_usb_guard_clear();
    CHECK_INT(duneos_usb_guard_boot(reg, &wb), DUNEOS_USB_BOOT_MODE_A);
    reg = duneos_usb_guard_arm(wb);
    CHECK_INT(duneos_usb_guard_boot(reg, &wb), DUNEOS_USB_BOOT_MODE_A);

    CHECK_INT(duneos_usb_guard_boot(0xDEADBEEFu, &wb), DUNEOS_USB_BOOT_MODE_A);
    CHECK_INT(duneos_usb_guard_boot(0, 0), DUNEOS_USB_BOOT_MODE_A);
}

static void test_commissioning_decision(void)
{
    CHECK_INT(duneos_usb_commission_decide(true, 0), DUNEOS_USB_COMMISSION_KEEP);
    CHECK_INT(duneos_usb_commission_decide(true, 90000), DUNEOS_USB_COMMISSION_KEEP);
    CHECK_INT(duneos_usb_commission_decide(false, 29999), DUNEOS_USB_COMMISSION_KEEP);
    CHECK_INT(duneos_usb_commission_decide(false, 30000), DUNEOS_USB_COMMISSION_FALLBACK);
    CHECK_INT(duneos_usb_commission_decide(false, 60000), DUNEOS_USB_COMMISSION_FALLBACK);
    CHECK_INT(duneos_usb_commission_hold_over(DUNEOS_USB_COMMISSION_HOLD_MS - 1), 0);
    CHECK_INT(duneos_usb_commission_hold_over(DUNEOS_USB_COMMISSION_HOLD_MS), 1);
    CHECK_INT(DUNEOS_USB_COMMISSION_HOLD_MS > DUNEOS_USB_COMMISSION_WDT_MS, 1);
}

static void test_pin_calls_on_the_connector(void)
{
    CHECK_INT(duneos_usb_gpio_on_connector(23), 0);
    CHECK_INT(duneos_usb_gpio_on_connector(24), 1);
    CHECK_INT(duneos_usb_gpio_on_connector(27), 1);
    CHECK_INT(duneos_usb_gpio_on_connector(28), 0);

    /* Swapped PHYs: ESP-IDF's pin functions would hit the OTG controller's pad. */
    for (int gpio = 24; gpio <= 27; gpio++)
        CHECK_INT(duneos_usb_pin_needs_raw(true, gpio), 1);
    CHECK_INT(duneos_usb_pin_needs_raw(true, 23), 0);
    CHECK_INT(duneos_usb_pin_needs_raw(true, 28), 0);
    CHECK_INT(duneos_usb_pin_needs_raw(true, 0), 0);
    /* Default wiring (mode B): the ESP-IDF functions mean what they do. */
    for (int gpio = 24; gpio <= 27; gpio++)
        CHECK_INT(duneos_usb_pin_needs_raw(false, gpio), 0);

    /* GPIO24/25 are the live D- and D+ while swapped: refused, never configured. */
    CHECK_INT(duneos_usb_pin_is_bus(true, 24), 1);
    CHECK_INT(duneos_usb_pin_is_bus(true, 25), 1);
    CHECK_INT(duneos_usb_pin_is_bus(true, 26), 0);
    CHECK_INT(duneos_usb_pin_is_bus(true, 27), 0);
    CHECK_INT(duneos_usb_pin_is_bus(false, 24), 0);
}

int main(void)
{
    test_p4_download_mask();
#ifdef DUNEOS_USB_BOOT_REASONS
    test_p4_mode_flag();
#else
    test_s3_mode_flag();
#endif
    test_crash_guard();
    test_commissioning_decision();
    test_download();
    test_bringup_decision();
    test_one_shot();
    test_reboot_arg();
    test_usbmode_arg();
    test_pin_calls_on_the_connector();
    return t_report("test_usb_boot_mode");
}
