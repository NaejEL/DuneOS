#pragma once

#include "esp_err.h"

/*
 * What stands between hal_wifi.c and the radio driver: DuneOS's own adapter (wifi_blob*.c, ESP32-S3)
 * or ESP-IDF's esp_wifi wrapper and event loop (hal_wifi_idf.c, every other chip and the comparison
 * build). Calls return 0 or -errno.
 */

/* Everything up to a radio that takes esp_wifi_* calls; -EBUSY when it is already up. */
int  wifi_backend_up(void);
/* The inverse, for a stopped radio: every byte is given back. Not an error when it is down. */
int  wifi_backend_down(void);
/* hal_wifi_set_event_cb() has set a callback. */
void wifi_backend_listen(void);

/* In hal_wifi.c: a HAL_WIFI_EVENT_* and its reason code, from a task that may block. */
void hal_wifi_deliver(int event, unsigned reason);
int  hal_wifi_errno(esp_err_t err);
