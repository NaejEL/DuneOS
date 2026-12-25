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

/* Mirrors LP_SYSTEM_REG_FORCE_DOWNLOAD_BOOT = BIT(2) in LP_SYSTEM_REG_SYS_CTRL_REG
 * (ESP32-P4). */
#define DUNEOS_P4_FORCE_DOWNLOAD_BOOT   (1u << 2)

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
/* A TU that keeps a reason (DUNEOS_USB_BOOT_REASONS: the ESP32-P4 driver) keeps it in bits 8-15, so its mode is the low byte; the ESP32-S3 keeps the
 * full half-word it always had, which holds its kernels byte for byte. */
#ifdef DUNEOS_USB_BOOT_REASONS
#define DUNEOS_USB_BOOT_MODE_MASK   0x000000FFu
#else
#define DUNEOS_USB_BOOT_MODE_MASK   0x0000FFFFu
#endif

/* Why a boot is mode B, kept in bits 8-15 of the same retained word so the next
 * boot can say it (the klog ring is ordinary RAM on the ESP32-P4). */
#define DUNEOS_USB_BOOT_REASON_SHIFT   8
#define DUNEOS_USB_BOOT_REASON_MASK    0x0000FF00u
#define DUNEOS_USB_REASON_USER          0   /* `usbmode jtag` */
#define DUNEOS_USB_REASON_CRASH_GUARD   1   /* two short boots in a row after the PHY was taken */
#define DUNEOS_USB_REASON_UNCONFIGURED  2   /* commissioning build: no host configured the bus in time */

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

/* The same sequence with the chip's own register and bit (Q1 option b of PORT-P4-11: the
 * ESP32-P4 driver restarts into mode B instead and does not call it). Header-only so the ESP32-S3
 * object of usb_boot_mode.c is the one it always was. */
static inline void duneos_download_perform_mask(volatile uint32_t *reg, uint32_t mask,
                                                void (*reset_hook)(void))
{
    if (reg) *reg |= mask;
    if (reset_hook) reset_hook();
}

/* -------------------------------------------------------------------------
 * Capability 2 — one-shot USB-mode flag
 * ---------------------------------------------------------------------- */

/* mode -> the value to store in the RTC retention register. */
static inline uint32_t duneos_usb_boot_encode(int mode)
{
    return DUNEOS_USB_BOOT_MAGIC | ((uint32_t)mode & DUNEOS_USB_BOOT_MODE_MASK);
}

static inline uint32_t duneos_usb_boot_encode_reason(int mode, int reason)
{
    return duneos_usb_boot_encode(mode) |
           (((uint32_t)reason << DUNEOS_USB_BOOT_REASON_SHIFT) & DUNEOS_USB_BOOT_REASON_MASK);
}

static inline int duneos_usb_boot_reason(uint32_t reg)
{
    return (int)((reg & DUNEOS_USB_BOOT_REASON_MASK) >> DUNEOS_USB_BOOT_REASON_SHIFT);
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
 * Capability 3 — the crash guard (ESP32-P4: the PHY is taken from USB-Serial-JTAG)
 *
 * One retained word. A boot that takes the PHY arms it; a boot that lives past
 * DUNEOS_USB_GUARD_SHORT_MS clears it, and so does every deliberate restart.
 * So at boot an armed word means the previous boot ended on its own inside the
 * window. Two of those in a row and the next boot is mode B.
 * ---------------------------------------------------------------------- */

#define DUNEOS_USB_GUARD_MAGIC       0x6D000000u
#define DUNEOS_USB_GUARD_MAGIC_MASK  0xFF000000u
#define DUNEOS_USB_GUARD_ARMED       0x00000100u
#define DUNEOS_USB_GUARD_BOOTS_MASK  0x000000FFu
#define DUNEOS_USB_GUARD_SHORT_MS    10000u
#define DUNEOS_USB_GUARD_LIMIT       2u

/* The boot decision; *writeback is the word to store (cleared when B is chosen). */
static inline int duneos_usb_guard_boot(uint32_t reg, uint32_t *writeback)
{
    uint32_t shorts = 0;
    if ((reg & DUNEOS_USB_GUARD_MAGIC_MASK) == DUNEOS_USB_GUARD_MAGIC) {
        shorts = reg & DUNEOS_USB_GUARD_BOOTS_MASK;
        if (reg & DUNEOS_USB_GUARD_ARMED)
            shorts++;
        else
            shorts = 0;
    }
    if (shorts >= DUNEOS_USB_GUARD_LIMIT) {
        if (writeback) *writeback = 0;
        return DUNEOS_USB_BOOT_MODE_B;
    }
    if (writeback) *writeback = DUNEOS_USB_GUARD_MAGIC | shorts;
    return DUNEOS_USB_BOOT_MODE_A;
}

/* The PHY was just taken: from here a reset that no code asked for is counted. */
static inline uint32_t duneos_usb_guard_arm(uint32_t reg)
{
    uint32_t shorts = ((reg & DUNEOS_USB_GUARD_MAGIC_MASK) == DUNEOS_USB_GUARD_MAGIC)
                          ? (reg & DUNEOS_USB_GUARD_BOOTS_MASK) : 0;
    return DUNEOS_USB_GUARD_MAGIC | DUNEOS_USB_GUARD_ARMED | shorts;
}

/* The boot lived past the window, or a restart was asked for. */
static inline uint32_t duneos_usb_guard_clear(void)
{
    return 0;
}

/* -------------------------------------------------------------------------
 * Capability 4 — the commissioning build's host timeout
 * ---------------------------------------------------------------------- */

#define DUNEOS_USB_COMMISSION_BUS_MS    30000u
#define DUNEOS_USB_COMMISSION_WDT_MS    60000u
#define DUNEOS_USB_COMMISSION_HOLD_MS   90000u

typedef enum {
    DUNEOS_USB_COMMISSION_KEEP = 0,
    DUNEOS_USB_COMMISSION_FALLBACK,
} duneos_usb_commission_t;

/* Not configured by a host within the limit, whatever the reason, is a fallback. */
static inline duneos_usb_commission_t
duneos_usb_commission_decide(bool configured, uint32_t elapsed_ms)
{
    if (configured || elapsed_ms < DUNEOS_USB_COMMISSION_BUS_MS)
        return DUNEOS_USB_COMMISSION_KEEP;
    return DUNEOS_USB_COMMISSION_FALLBACK;
}

/* The build gives the connector back after this long whatever the host did: a board a host
 * configured and then lost would otherwise stay silent until a power cut. */
static inline bool duneos_usb_commission_hold_over(uint32_t elapsed_ms)
{
    return elapsed_ms >= DUNEOS_USB_COMMISSION_HOLD_MS;
}

/* -------------------------------------------------------------------------
 * Capability 5 — pin calls on the shared connector's pads (ESP32-P4)
 *
 * ESP-IDF's gpio_ll_func_sel() and gpio_ll_pullup_dis() (esp32p4) assume the default PHY wiring:
 * a call on GPIO24/25 writes USB-Serial-JTAG's pad and pull-up bits, one on GPIO26/27 writes the
 * OTG controller's. With the PHYs swapped it is the other way round: configuring GPIO26/27 (UART1,
 * a /dev/gpiochip0 request) switches off, even for a microsecond, the pad of the OTG controller
 * that now sits on PHY 0; its receiver reads SE0, which is a bus reset, and the enumeration is
 * lost. So while the PHYs are swapped no ESP-IDF pin function may touch GPIO24-27: the kernel
 * configures them with its own register writes (hal_usb.h, arch/xtensa_esp32s3/hal/ll_pad.h).
 * ---------------------------------------------------------------------- */

#define DUNEOS_USB_CONNECTOR_GPIO_FIRST 24
#define DUNEOS_USB_CONNECTOR_GPIO_LAST  27

static inline bool duneos_usb_gpio_on_connector(int gpio)
{
    return gpio >= DUNEOS_USB_CONNECTOR_GPIO_FIRST && gpio <= DUNEOS_USB_CONNECTOR_GPIO_LAST;
}

/* A pin the kernel must configure itself, not through ESP-IDF. */
static inline bool duneos_usb_pin_needs_raw(bool phys_swapped, int gpio)
{
    return phys_swapped && duneos_usb_gpio_on_connector(gpio);
}

/* GPIO24/25 are the live D- and D+ of the OTG controller while the PHYs are swapped: a pin request
 * on them is refused with -EBUSY. GPIO26/27 are free pads, configured raw. */
static inline bool duneos_usb_pin_is_bus(bool phys_swapped, int gpio)
{
    return phys_swapped && (gpio == DUNEOS_USB_CONNECTOR_GPIO_FIRST ||
                            gpio == DUNEOS_USB_CONNECTOR_GPIO_FIRST + 1);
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
