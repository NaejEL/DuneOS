/* hostap's AES block functions (aes.h) over DuneOS's AES engine contract. The modes above them (CBC, CTR, CMAC, CCM,
 * GCM, SIV, key wrap) are hostap's own files. */
#include "utils/includes.h"
#include "utils/common.h"
#include "crypto/aes.h"

#include "duneos/hal_crypto.h"

typedef struct {
    size_t  key_len;
    uint8_t key[];
} aes_ctx_t;

void *aes_encrypt_init(const u8 *key, size_t len)
{
    if (len != 16 && len != 32) return NULL;  /* no engine of the family but the ESP32's has 192 bits; no cipher of WiFi has */
    aes_ctx_t *c = os_malloc(sizeof(*c) + len);
    if (!c) return NULL;
    c->key_len = len;
    os_memcpy(c->key, key, len);
    duneos_hal_aes_open();
    return c;
}

int aes_encrypt(void *ctx, const u8 *plain, u8 *crypt)
{
    const aes_ctx_t *c = ctx;
    duneos_hal_aes_block(c->key, c->key_len, false, plain, crypt);
    return 0;
}

void aes_encrypt_deinit(void *ctx)
{
    aes_ctx_t *c = ctx;
    if (!c) return;
    duneos_hal_aes_close();
    forced_memzero(c->key, c->key_len);
    os_free(c);
}

void *aes_decrypt_init(const u8 *key, size_t len)
{
    return aes_encrypt_init(key, len);
}

int aes_decrypt(void *ctx, const u8 *crypt, u8 *plain)
{
    const aes_ctx_t *c = ctx;
    duneos_hal_aes_block(c->key, c->key_len, true, crypt, plain);
    return 0;
}

void aes_decrypt_deinit(void *ctx)
{
    aes_encrypt_deinit(ctx);
}
