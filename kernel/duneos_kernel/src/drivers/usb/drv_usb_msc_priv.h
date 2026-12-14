#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "duneos/msc_guard.h"

/* True once drv_usb_register() created the storage. Tracked here: asking
 * esp_tinyusb for its state would take its storage mutex. */
bool drv_usb_msc_storage_ready(void);

/* Feeds the ownership state machine (msc_guard.c). */
void drv_usb_msc_host_event(duneos_msc_event_t ev);

/* esp_tinyusb's tud_msc_read10_cb/write10_cb, redirected here by the linker
 * (-Wl,--wrap in kernel/duneos_kernel/CMakeLists.txt). */
int32_t __wrap_tud_msc_read10_cb(uint8_t lun, uint32_t lba, uint32_t offset,
                                 void *buffer, uint32_t bufsize);
int32_t __wrap_tud_msc_write10_cb(uint8_t lun, uint32_t lba, uint32_t offset,
                                  uint8_t *buffer, uint32_t bufsize);
