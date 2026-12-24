#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
typedef struct rmt_channel_t *rmt_channel_handle_t;
typedef int gpio_num_t;
#define RMT_CLK_SRC_DEFAULT 0
typedef struct { uint32_t frequency_hz; float duty_cycle; struct { bool polarity_active_low, always_on; } flags; } rmt_carrier_config_t;
esp_err_t rmt_enable(rmt_channel_handle_t chan);
esp_err_t rmt_disable(rmt_channel_handle_t chan);
esp_err_t rmt_del_channel(rmt_channel_handle_t chan);
esp_err_t rmt_apply_carrier(rmt_channel_handle_t chan, const rmt_carrier_config_t *cfg);
