#pragma once
/* The AES engine as the LL header drives it: ../../engine_model.c computes. A register written with the clock off, in
 * reset or outside a critical section is an error of the code under test. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef enum { ESP_AES_STATE_IDLE = 0, ESP_AES_STATE_BUSY = 1 } esp_aes_state_t;
void aes_ll_enable_bus_clock(bool on);
void aes_ll_reset_register(void);
void aes_ll_set_mode(int mode, uint8_t key_bytes);
uint8_t aes_ll_write_key(const uint8_t *key, size_t words);
void aes_ll_write_block(const uint8_t *in);
void aes_ll_start_transform(void);
esp_aes_state_t aes_ll_get_state(void);
void aes_ll_read_block(void *out);
