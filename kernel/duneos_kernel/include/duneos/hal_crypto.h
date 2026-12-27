/*
 * duneos/hal_crypto.h — DuneOS Hardware Interface: SHA and AES block engines
 *
 * Pure-C public API, no SDK types. Implementation: arch/xtensa_esp32s3/hal/hal_crypto.c; a chip whose engine
 * cannot do one of the two compiles a software version of the same functions.
 *
 * An engine keeps nothing between two calls: each one loads the state or the key, runs with the interrupts of its
 * core off for a few microseconds, and reads the result. Two cores interleave freely, and a task deleted at any
 * point leaves nothing locked; at worst the engine's clock stays on.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DUNEOS_SHA_BLOCK_LEN  64
#define DUNEOS_SHA1_LEN       20
#define DUNEOS_SHA256_LEN     32
#define DUNEOS_AES_BLOCK_LEN  16

typedef enum { DUNEOS_SHA1, DUNEOS_SHA256 } duneos_sha_t;

/* Around the calls of one user, from a task. close erases what the engine still holds. */
void duneos_hal_sha_open(void);
void duneos_hal_sha_close(void);
void duneos_hal_aes_open(void);
void duneos_hal_aes_close(void);

/* One compression per 64-byte block. state holds the digest as its bytes (big-endian words), so the state after the
 * last block is the digest. Both pointers are word-aligned. */
void duneos_hal_sha_blocks(duneos_sha_t alg, uint32_t *state, const uint32_t *blocks, size_t count);

/* One block. key_len: 16 or 32 bytes, the lengths every engine has. No alignment needed; in may be out. */
void duneos_hal_aes_block(const uint8_t *key, size_t key_len, bool decrypt, const uint8_t in[DUNEOS_AES_BLOCK_LEN],
                          uint8_t out[DUNEOS_AES_BLOCK_LEN]);

#ifdef __cplusplus
}
#endif
