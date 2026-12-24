#pragma once
#include "driver/rmt_encoder.h"
typedef struct { gpio_num_t gpio_num; int clk_src; uint32_t resolution_hz; size_t mem_block_symbols;
                 size_t trans_queue_depth; struct { uint32_t init_level; } flags; } rmt_tx_channel_config_t;
typedef struct { int loop_count; struct { uint32_t eot_level; } flags; } rmt_transmit_config_t;
esp_err_t rmt_new_tx_channel(const rmt_tx_channel_config_t *cfg, rmt_channel_handle_t *out);
esp_err_t rmt_transmit(rmt_channel_handle_t chan, rmt_encoder_handle_t enc, const void *payload,
                       size_t payload_bytes, const rmt_transmit_config_t *cfg);
esp_err_t rmt_tx_wait_all_done(rmt_channel_handle_t chan, int timeout_ms);
typedef struct { size_t num_symbols; } rmt_tx_done_event_data_t;
typedef bool (*rmt_tx_done_callback_t)(rmt_channel_handle_t chan, const rmt_tx_done_event_data_t *ev, void *user);
typedef struct { rmt_tx_done_callback_t on_trans_done; } rmt_tx_event_callbacks_t;
esp_err_t rmt_tx_register_event_callbacks(rmt_channel_handle_t chan, const rmt_tx_event_callbacks_t *cbs, void *user);
