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

int main(void)
{
    test_download();
    test_bringup_decision();
    test_one_shot();
    test_reboot_arg();
    test_usbmode_arg();
    return t_report("test_usb_boot_mode");
}
