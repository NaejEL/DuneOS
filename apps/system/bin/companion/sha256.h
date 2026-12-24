#pragma once

/* SHA-256 (FIPS 180-4), incremental. Written for fwupd, which has no libc hash to call. */

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t h[8];
    uint64_t bytes;
    uint8_t  block[64];
    size_t   fill;
} sha256_t;

#define SHA256_HEX_LEN 64

void sha256_init(sha256_t *s);
void sha256_update(sha256_t *s, const void *data, size_t len);
/* The digest as 64 lower-case hex characters and a NUL: `hex` holds 65 bytes. */
void sha256_final_hex(sha256_t *s, char *hex);
