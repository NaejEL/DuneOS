#pragma once
/* The types and the flags of ESP-IDF 6.1.1's esp_intr_alloc.h, for test_hal_ll_intr.c. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include "esp_err.h"
#define ESP_INTR_FLAG_LEVEL1         (1 << 1)
#define ESP_INTR_FLAG_LEVEL2         (1 << 2)
#define ESP_INTR_FLAG_LEVEL3         (1 << 3)
#define ESP_INTR_FLAG_LEVEL4         (1 << 4)
#define ESP_INTR_FLAG_LEVEL5         (1 << 5)
#define ESP_INTR_FLAG_LEVEL6         (1 << 6)
#define ESP_INTR_FLAG_NMI            (1 << 7)
#define ESP_INTR_FLAG_SHARED         (1 << 8)
#define ESP_INTR_FLAG_EDGE           (1 << 9)
#define ESP_INTR_FLAG_IRAM           (1 << 10)
#define ESP_INTR_FLAG_INTRDISABLED   (1 << 11)
#define ESP_INTR_FLAG_SHARED_PRIVATE (1 << 12)
#define ESP_INTR_FLAG_LOWMED         (ESP_INTR_FLAG_LEVEL1 | ESP_INTR_FLAG_LEVEL2 | ESP_INTR_FLAG_LEVEL3)
#define ESP_INTR_FLAG_HIGH           (ESP_INTR_FLAG_LEVEL4 | ESP_INTR_FLAG_LEVEL5 | ESP_INTR_FLAG_LEVEL6 | ESP_INTR_FLAG_NMI)
#define ESP_INTR_FLAG_LEVELMASK      (ESP_INTR_FLAG_LOWMED | ESP_INTR_FLAG_HIGH)
typedef void (*intr_handler_t)(void *arg);
typedef struct intr_handle_data_t *intr_handle_t;
typedef struct {
    int            source;
    uint32_t       intrstatusreg;
    uint32_t       intrstatusmask;
    intr_handler_t handler;
    int            flags;
    void          *arg;
    struct {
        intr_handle_t handle;
        const char   *name;
    } bind_by;
} esp_intr_alloc_info_t;
