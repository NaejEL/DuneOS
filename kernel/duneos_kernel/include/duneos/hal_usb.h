#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * hal_usb.h — what the USB driver needs of a chip whose one connector is shared
 * between USB-Serial-JTAG and the OTG controller (the ESP32-P4). Implemented by
 * arch/riscv32/hal/hal_usb.c; only a board that declares usb.otg_port
 * (DUNEOS_USB_OTG_PHY in board_config.h) calls it.
 */

/* Two words that survive a software reset and read zero after a power-on reset. */
typedef enum {
    DUNEOS_HAL_USB_RET_MODE = 0,   /* the one-shot USB mode flag (usb_boot_mode.h) */
    DUNEOS_HAL_USB_RET_GUARD,      /* the crash guard */
} duneos_hal_usb_ret_t;

uint32_t duneos_hal_usb_retained_read(duneos_hal_usb_ret_t word);
void     duneos_hal_usb_retained_write(duneos_hal_usb_ret_t word, uint32_t value);

/* Hand the connector's PHY to the OTG controller / give it back to USB-Serial-JTAG. */
void duneos_hal_usb_phy_take(void);
void duneos_hal_usb_phy_release(void);

/* The state of eFuse USB_PHY_SEL, for the boot log. */
bool duneos_hal_usb_efuse_phy_sel(void);

/* Whether USB-Serial-JTAG's pad is on, for the boot log: it must be off while the OTG
 * controller owns the PHY, since USB-Serial-JTAG then sits on GPIO26/27. */
bool duneos_hal_usb_jtag_pad_enabled(void);

/* A reset of the whole digital system. Not esp_restart(): that resets the CPUs only. */
void duneos_hal_usb_core_reset(void) __attribute__((noreturn));

/* True when the calling task is the liveness checker: its reboot is a fault, not a restart
 * the code asked for, so the crash guard must stay armed. */
bool duneos_hal_usb_restart_is_fault(void);

/* The low-power watchdog, set to reset the RTC domain (which gives the PHY back). */
void duneos_hal_usb_lpwdt_arm(uint32_t timeout_ms);
void duneos_hal_usb_lpwdt_feed(void);
void duneos_hal_usb_lpwdt_disarm(void);

#ifdef CONFIG_DUNEOS_USB_COMMISSION
/* The commissioning build's flight recorder (hal_usb.c): sample once a second, read the
 * report in the next boot, line by line (false at the end). The kept memory survives a reset. */
void duneos_hal_usb_diag_reset(void);
void duneos_hal_usb_diag_sample(uint32_t t_ms, uint32_t flags);
bool duneos_hal_usb_diag_valid(void);
bool duneos_hal_usb_diag_line(uint32_t n, char *buf, size_t size);
#endif
