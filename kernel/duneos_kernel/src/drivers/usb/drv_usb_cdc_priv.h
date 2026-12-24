#pragma once
#include "board_config.h"
#include "tinyusb_cdc_acm.h"
#include "duneos/usb_touch.h"

/* Called by drv_usb.c before tinyusb_driver_install() */
void drv_usb_cdc_preinit(void);

/* The TinyUSB install failed: the port stays registered but answers ENODEV (P4 only: it is
 * the open() guard there). */
#ifdef DUNEOS_USB_OTG_PHY
void drv_usb_cdc_disable(void);
#endif

/* Redirect esp_log output to CDC — call after tinyusb_cdcacm_init() */
void drv_usb_cdc_attach_log(void);

/* TinyUSB CDC callbacks — wired by drv_usb.c */
void drv_usb_cdc_rx_cb(int itf, cdcacm_event_t *event);
void drv_usb_cdc_line_state_cb(int itf, cdcacm_event_t *event);
void drv_usb_cdc_line_coding_cb(int itf, cdcacm_event_t *event);

/* RESET-01: runs in the TinyUSB task; resets through the ROM, takes no lock. */
void drv_usb_touch_perform(duneos_usb_touch_action_t action);
