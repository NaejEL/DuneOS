#pragma once
#include <stddef.h>
#include "driver/rmt_common.h"
typedef struct rmt_encoder_t *rmt_encoder_handle_t;
typedef union { struct { uint32_t duration0 : 15, level0 : 1, duration1 : 15, level1 : 1; }; uint32_t val; } rmt_symbol_word_t;
typedef size_t (*rmt_simple_encode_cb_t)(const void *data, size_t data_size, size_t symbols_written,
                                         size_t symbols_free, rmt_symbol_word_t *symbols, bool *done, void *arg);
typedef struct { rmt_simple_encode_cb_t callback; void *arg; size_t min_chunk_size; } rmt_simple_encoder_config_t;
esp_err_t rmt_new_simple_encoder(const rmt_simple_encoder_config_t *cfg, rmt_encoder_handle_t *out);
esp_err_t rmt_del_encoder(rmt_encoder_handle_t enc);
