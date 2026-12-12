#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/*
 * usb_boot_mode.h — pure logic for SPEC-usb-01 (software download-mode entry
 * and the one-shot USB-mode switch for native-USB boards).
 *
 * Pure: no ESP-IDF, no FreeRTOS, no register access. The SoC addresses and the
 * reset call live in the kernel wrappers (drv_usb.c); everything here is the
 * decidable logic so tests/host/test_usb_boot_mode.c compiles the shipped
 * source with gcc. The real register bit values are mirrored below and must
 * stay equal to soc/rtc_cntl_reg.h (asserted at the call site).
 */

/* Mirrors RTC_CNTL_FORCE_DOWNLOAD_BOOT = BIT(0) in RTC_CNTL_OPTION1_REG. */
#define DUNEOS_RTC_FORCE_DOWNLOAD_BOOT  (1u << 0)

/* The next boot's USB personality, persisted in one RTC_CNTL_STORE register. */
#define DUNEOS_USB_BOOT_MODE_A  0   /* TinyUSB OTG: CDC + MSC (default) */
#define DUNEOS_USB_BOOT_MODE_B  1   /* skip TinyUSB: internal PHY stays USB-Serial-JTAG */

/*
 * STORE-register token: magic in the high 16 bits, mode in the low 16. A
 * power-on / brownout reset zeroes the STORE registers, so a cold boot never
 * matches the magic and always resolves to mode A — the un-brick guarantee.
 */
#define DUNEOS_USB_BOOT_MAGIC_MASK  0xFFFF0000u
#define DUNEOS_USB_BOOT_MAGIC       0x55B00000u
#define DUNEOS_USB_BOOT_MODE_MASK   0x0000FFFFu

/* -------------------------------------------------------------------------
 * Capability 1 — force download boot
 * ---------------------------------------------------------------------- */

/*
 * Sets DUNEOS_RTC_FORCE_DOWNLOAD_BOOT in *option1, THEN invokes reset_hook.
 * The ordering is the contract: the ROM only honours the bit if it is set
 * before the reset fires. Pure — the caller supplies the register address and
 * the reset function (the real one does not return).
 */
void duneos_download_perform(volatile uint32_t *option1, void (*reset_hook)(void));

/* -------------------------------------------------------------------------
 * Capability 2 — one-shot USB-mode flag
 * ---------------------------------------------------------------------- */

/* mode -> the value to store in the RTC retention register. */
static inline uint32_t duneos_usb_boot_encode(int mode)
{
    return DUNEOS_USB_BOOT_MAGIC | ((uint32_t)mode & DUNEOS_USB_BOOT_MODE_MASK);
}

/* True when the retention register carries our magic (a flag was written). */
static inline bool duneos_usb_boot_flag_valid(uint32_t reg)
{
    return (reg & DUNEOS_USB_BOOT_MAGIC_MASK) == DUNEOS_USB_BOOT_MAGIC;
}

/* The requested mode, defaulting to A when no valid flag is present. */
static inline int duneos_usb_boot_mode(uint32_t reg)
{
    if (duneos_usb_boot_flag_valid(reg) &&
        (reg & DUNEOS_USB_BOOT_MODE_MASK) == DUNEOS_USB_BOOT_MODE_B)
        return DUNEOS_USB_BOOT_MODE_B;
    return DUNEOS_USB_BOOT_MODE_A;
}

/* The early-boot decision: true to bring up TinyUSB (mode A), false to skip it. */
static inline bool duneos_usb_boot_bringup(uint32_t reg)
{
    return duneos_usb_boot_mode(reg) == DUNEOS_USB_BOOT_MODE_A;
}

/*
 * One-shot consume: returns the mode for this boot and writes the cleared
 * value (0) to *writeback, so a re-read resolves to mode A. (A power-on reset
 * clears the register in hardware too; this is the warm-reset path.)
 */
static inline int duneos_usb_boot_consume(uint32_t reg, uint32_t *writeback)
{
    int mode = duneos_usb_boot_mode(reg);
    if (writeback) *writeback = 0;
    return mode;
}

/* -------------------------------------------------------------------------
 * Userspace command argument parsing (reboot, usbmode)
 * ---------------------------------------------------------------------- */

/* `reboot download` -> true; a bare reboot or any other arg -> false. */
static inline bool duneos_reboot_arg_is_download(int argc, char *const argv[])
{
    return argc >= 2 && argv[1] && strcmp(argv[1], "download") == 0;
}

/* "jtag" -> mode B, "otg" -> mode A, anything else -> false (no write). */
static inline bool duneos_usbmode_parse_arg(const char *arg, int *mode_out)
{
    if (!arg) return false;
    if (strcmp(arg, "jtag") == 0) { if (mode_out) *mode_out = DUNEOS_USB_BOOT_MODE_B; return true; }
    if (strcmp(arg, "otg")  == 0) { if (mode_out) *mode_out = DUNEOS_USB_BOOT_MODE_A; return true; }
    return false;
}
