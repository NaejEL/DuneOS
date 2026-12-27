#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * hal_usb.h — what the USB driver needs of a chip: its full-speed OTG controller, and the one
 * connector that controller shares with USB-Serial-JTAG. The controller is
 * arch/xtensa_esp32s3/hal/hal_usb_otg.c and hal_usb_dwc2.c on both chips; the connector is
 * hal_usb.c of arch/xtensa_esp32s3 (ESP32-S3) and of arch/riscv32 (ESP32-P4). What says "P4" is
 * called by a board that declares usb.otg_port only (DUNEOS_USB_OTG_PHY in board_config.h).
 */

/* The controller as a device: clock, reset, internal PHY, constant B session. */
void duneos_hal_usb_otg_start(void);
void duneos_hal_usb_otg_stop(void);

/* Its interrupt, on the calling core, to a flash function; NULL gives it back. 0 or -ENOSPC. */
int  duneos_hal_usb_otg_intr(void (*handler)(void));
bool duneos_hal_usb_otg_intr_on(void);

/* False when the TinyUSB driver, as it was built, cannot run this controller. */
bool duneos_hal_usb_dwc2_usable(void);

/* A buffer the controller reads (to_memory) or wrote. It owns whole cache lines (P4). */
bool duneos_hal_usb_cache_sync(const void *buf, size_t n, bool to_memory);

/* The chip's own MAC address, the USB serial number. */
bool duneos_hal_usb_chip_mac(uint8_t mac[6]);

/* Two words that survive a software reset and read zero after a power-on reset, which the reset
 * button is. On the ESP32-S3 the guard also reads zero after a deep sleep and a brownout. */
typedef enum {
    DUNEOS_HAL_USB_RET_MODE = 0,   /* the one-shot USB mode flag (usb_boot_mode.h) */
    DUNEOS_HAL_USB_RET_GUARD,      /* the crash guard */
} duneos_hal_usb_ret_t;

uint32_t duneos_hal_usb_retained_read(duneos_hal_usb_ret_t word);
void     duneos_hal_usb_retained_write(duneos_hal_usb_ret_t word, uint32_t value);

/* Give the connector's PHY to USB-Serial-JTAG / hand it to the OTG controller (P4: on the S3
 * duneos_hal_usb_otg_start() does). */
void duneos_hal_usb_phy_release(void);
void duneos_hal_usb_phy_take(void);

/* Restart into the ROM's download mode (S3). */
void duneos_hal_usb_enter_download(void) __attribute__((noreturn));

/* The state of eFuse USB_PHY_SEL, for the boot log (P4). */
bool duneos_hal_usb_efuse_phy_sel(void);

/* P4: whether USB-Serial-JTAG's pad is on, for the boot log: it must be off while the OTG
 * controller owns the PHY, since USB-Serial-JTAG then sits on GPIO26/27. */
bool duneos_hal_usb_jtag_pad_enabled(void);

/* A reset of the whole digital system. Not esp_restart(): that resets the CPUs only. */
void duneos_hal_usb_core_reset(void) __attribute__((noreturn));

/* P4: true when the calling task is the liveness checker: its reboot is a fault, not a restart
 * the code asked for, so the crash guard must stay armed. */
bool duneos_hal_usb_restart_is_fault(void);

/* P4: the low-power watchdog, set to reset the RTC domain (which gives the PHY back). */
void duneos_hal_usb_lpwdt_arm(uint32_t timeout_ms);
void duneos_hal_usb_lpwdt_feed(void);

#ifdef CONFIG_DUNEOS_USB_COMMISSION
/* The commissioning build's flight recorder (hal_usb.c): sample once a second, read the
 * report in the next boot, line by line (false at the end). The kept memory survives a reset. */
void duneos_hal_usb_diag_reset(void);
void duneos_hal_usb_diag_sample(uint32_t t_ms, bool mounted);
bool duneos_hal_usb_diag_valid(void);
bool duneos_hal_usb_diag_line(uint32_t n, char *buf, size_t size);
#endif

/*
 * The ESP32-P4's GPIO24-27 are the connector's pads: with the PHYs swapped (mode A), ESP-IDF's
 * pin functions write the OTG controller's pad bits from those pin numbers and stop its
 * enumeration (usb_boot_mode.h, capability 5). A pin path asks duneos_hal_usb_pin_shared() and,
 * when it is true, writes the IO MUX field and nothing of a USB controller (arch/.../ll_pad.h).
 * Without usb.otg_port both predicates are false.
 */
#include "board_config.h"
#ifdef DUNEOS_USB_OTG_PHY
/* True for GPIO24-27 while the PHYs are swapped: write only the IO MUX field of the pad. */
bool duneos_hal_usb_pin_shared(int gpio);
/* True for GPIO24/25 while the PHYs are swapped: the live D- and D+, no pin request may take them. */
bool duneos_hal_usb_pin_bus(int gpio);
#else
static inline bool duneos_hal_usb_pin_shared(int gpio)
{
    (void)gpio;
    return false;
}
static inline bool duneos_hal_usb_pin_bus(int gpio)
{
    (void)gpio;
    return false;
}
#endif
