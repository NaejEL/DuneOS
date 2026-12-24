#pragma once

/*
 * SHA-256 (FIPS 180-4), no allocation, no dependency: the digest `sha256sum` prints.
 * Compiled into the app that needs it and into tests/host.
 */

#include <stddef.h>
#include <stdint.h>

#define SHA256_DIGEST_LEN 32
#define SHA256_HEX_LEN    65   /* 64 digits and the NUL */

typedef struct {
    uint32_t state[8];
    uint64_t bytes;
    uint8_t  block[64];
} sha256_ctx_t;

void sha256_init(sha256_ctx_t *c);
void sha256_update(sha256_ctx_t *c, const void *data, size_t len);
void sha256_final(sha256_ctx_t *c, uint8_t out[SHA256_DIGEST_LEN]);

/* Lower-case hexadecimal of a digest, NUL-terminated. */
void sha256_hex(const uint8_t digest[SHA256_DIGEST_LEN], char out[SHA256_HEX_LEN]);
