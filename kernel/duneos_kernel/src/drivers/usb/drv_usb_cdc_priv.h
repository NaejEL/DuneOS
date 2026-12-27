#pragma once
#include "duneos/usb_touch.h"

/* Buffers and locks of /dev/ttyGS0, before the device starts. */
void drv_usb_cdc_preinit(void);

/* The device did not start: the port stays registered but answers ENODEV. */
void drv_usb_cdc_disable(void);

/* Send esp_log output to CDC — once the device task runs */
void drv_usb_cdc_attach_log(void);

/* RESET-01: runs in the TinyUSB task; resets through the ROM, takes no lock. */
void drv_usb_touch_perform(duneos_usb_touch_action_t action);
