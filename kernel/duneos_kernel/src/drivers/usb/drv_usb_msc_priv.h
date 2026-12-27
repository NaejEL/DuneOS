#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "duneos/msc_guard.h"

/* True once drv_usb_register() found a mounted card. */
bool drv_usb_msc_storage_ready(void);

/* Feeds the ownership state machine (msc_guard.c). */
void drv_usb_msc_host_event(duneos_msc_event_t ev);
