#pragma once

/*
 * The ESP-IDF error a mount or a filesystem call returned, as the -errno the
 * vfs.h functions report (ADR 001). Header-only so a host test can run it; off
 * target the codes are the ESP-IDF values, which are part of its stable API.
 */

#include <errno.h>

#ifdef ESP_PLATFORM
#include "esp_err.h"
#else
#define ESP_OK               0
#define ESP_FAIL             (-1)
#define ESP_ERR_NO_MEM       0x101
#define ESP_ERR_INVALID_ARG  0x102
#define ESP_ERR_NOT_FOUND    0x105
#define ESP_ERR_TIMEOUT      0x107
#endif

static inline int duneos_esp_err_to_errno(int err)
{
    switch (err) {
    case ESP_OK:               return 0;
    case ESP_ERR_NO_MEM:       return -ENOMEM;
    case ESP_ERR_TIMEOUT:      return -ETIMEDOUT;
    case ESP_ERR_NOT_FOUND:    return -ENODEV;
    case ESP_ERR_INVALID_ARG:  return -EINVAL;
    default:                   return -EIO;
    }
}
