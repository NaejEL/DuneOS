#pragma once
#include <stdint.h>
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_ERR_INVALID_ARG   0x102
#define ESP_ERR_INVALID_STATE 0x103
#define ESP_ERR_NOT_SUPPORTED 0x106
typedef struct ldo_regulator_channel_t *esp_ldo_channel_handle_t;
typedef struct {
    int chan_id, voltage_mv;
    uint32_t voltage_stable_delay_us;
    struct { uint32_t adjustable : 1, owned_by_hw : 1; } flags;
} esp_ldo_channel_config_t;
