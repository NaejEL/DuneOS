#pragma once

#include <stddef.h>

typedef int esp_err_t;
#define ESP_OK                         0
#define ESP_ERR_INVALID_ARG            0x102
#define ESP_ERR_NOT_SUPPORTED          0x106
#define ESP_CACHE_MSYNC_FLAG_INVALIDATE (1 << 0)
#define ESP_CACHE_MSYNC_FLAG_UNALIGNED  (1 << 1)
#define ESP_CACHE_MSYNC_FLAG_DIR_C2M    (1 << 2)
#define ESP_CACHE_MSYNC_FLAG_DIR_M2C    (1 << 3)
#define ESP_CACHE_MSYNC_FLAG_TYPE_DATA  (1 << 4)
#define ESP_CACHE_MSYNC_FLAG_TYPE_INST  (1 << 5)

esp_err_t __wrap_esp_cache_msync(void *addr, size_t n, int flags);
