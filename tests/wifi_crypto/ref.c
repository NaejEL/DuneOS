#include "ref.h"

#include <stdlib.h>
#include <string.h>

#include "duneos/sha256.h"

void SHA1Transform(uint32_t state[5], const unsigned char buffer[64]);
/* hostap's aes-internal-enc.c and aes-internal-dec.c, compiled under these names. */
void *ref_aes_encrypt_init(const uint8_t *key, size_t len);
int   ref_aes_encrypt(void *ctx, const uint8_t *in, uint8_t *out);
void  ref_aes_encrypt_deinit(void *ctx);
void *ref_aes_decrypt_init(const uint8_t *key, size_t len);
int   ref_aes_decrypt(void *ctx, const uint8_t *in, uint8_t *out);
void  ref_aes_decrypt_deinit(void *ctx);

void ref_sha1_block(uint32_t state_be[5], const uint8_t block[64])
{
    uint32_t h[5];
    for (int i = 0; i < 5; i++) h[i] = __builtin_bswap32(state_be[i]);
    SHA1Transform(h, block);
    for (int i = 0; i < 5; i++) state_be[i] = __builtin_bswap32(h[i]);
}

void ref_sha256_block(uint32_t state_be[8], const uint8_t block[64])
{
    sha256_ctx_t c = { 0 };
    for (int i = 0; i < 8; i++) c.state[i] = __builtin_bswap32(state_be[i]);
    sha256_update(&c, block, 64);
    for (int i = 0; i < 8; i++) state_be[i] = __builtin_bswap32(c.state[i]);
}

void ref_aes_block(const uint8_t *key, size_t key_len, bool decrypt, const uint8_t in[16], uint8_t out[16])
{
    void *c = decrypt ? ref_aes_decrypt_init(key, key_len) : ref_aes_encrypt_init(key, key_len);
    if (decrypt) {
        ref_aes_decrypt(c, in, out);
        ref_aes_decrypt_deinit(c);
    } else {
        ref_aes_encrypt(c, in, out);
        ref_aes_encrypt_deinit(c);
    }
}
