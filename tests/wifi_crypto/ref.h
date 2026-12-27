#pragma once
/* Software versions the engines are compared with: hostap's AES and SHA-1, lib/sha256. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
void ref_sha1_block(uint32_t state_be[5], const uint8_t block[64]);
void ref_sha256_block(uint32_t state_be[8], const uint8_t block[64]);
void ref_aes_block(const uint8_t *key, size_t key_len, bool decrypt, const uint8_t in[16], uint8_t out[16]);
