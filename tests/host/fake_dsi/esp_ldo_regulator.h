#pragma once
#include "ll_idf.h"
typedef struct ldo_s *esp_ldo_channel_handle_t;
typedef struct { int chan_id, voltage_mv; } esp_ldo_channel_config_t;
esp_err_t esp_ldo_acquire_channel(const esp_ldo_channel_config_t *c, esp_ldo_channel_handle_t *h);
esp_err_t esp_ldo_release_channel(esp_ldo_channel_handle_t h);
