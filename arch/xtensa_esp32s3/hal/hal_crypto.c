/*
 * arch/xtensa_esp32s3/hal/hal_crypto.c — duneos/hal_crypto.h on the SHA and AES engines (S3), the AES engine (ESP32)
 *
 * Block by block, no DMA: WiFi hashes and encrypts at most a frame at a time.
 */
#include "duneos/hal_crypto.h"

#include <string.h>

#include "duneos/osal.h"
#include "hal/aes_ll.h"
#include "hal/aes_types.h"
#include "ll_idf.h"
#include "soc/soc_caps.h"

#define WORDS(bytes) ((bytes) / sizeof(uint32_t))

/* Users of each engine, under the clock gate lock. A task deleted before its close leaves the clock on, no more. */
static unsigned s_aes_users;
static osal_spinlock_t s_aes_lock = OSAL_SPINLOCK_INIT;

static void wipe(uint32_t *words, size_t count)
{
    for (volatile uint32_t *w = words; count > 0; count--)
        *w++ = 0;
}

#if SOC_SHA_SUPPORT_RESUME  /* the plain ESP32's engine cannot load a state: its SHA is software */
#include "hal/sha_ll.h"

static unsigned s_sha_users;
static osal_spinlock_t s_sha_lock = OSAL_SPINLOCK_INIT;

void duneos_hal_sha_open(void)
{
    LL_PERIPH_ATOMIC() {
        if (s_sha_users++ == 0) {
            sha_ll_enable_bus_clock(true);
            sha_ll_reset_register();
        }
    }
}

void duneos_hal_sha_close(void)
{
    static const uint32_t zero[WORDS(DUNEOS_SHA_BLOCK_LEN)];
    osal_critical_enter(&s_sha_lock);
    sha_ll_fill_text_block(zero, WORDS(DUNEOS_SHA_BLOCK_LEN));
    sha_ll_write_digest(SHA2_256, (void *)zero, WORDS(DUNEOS_SHA256_LEN));
    osal_critical_exit(&s_sha_lock);
    LL_PERIPH_ATOMIC() {
        if (--s_sha_users == 0) sha_ll_enable_bus_clock(false);
    }
}

void duneos_hal_sha_blocks(duneos_sha_t alg, uint32_t *state, const uint32_t *blocks, size_t count)
{
    const esp_sha_type type = alg == DUNEOS_SHA1 ? SHA1 : SHA2_256;
    const size_t words = WORDS(alg == DUNEOS_SHA1 ? DUNEOS_SHA1_LEN : DUNEOS_SHA256_LEN);
    for (; count > 0; count--, blocks += WORDS(DUNEOS_SHA_BLOCK_LEN)) {
        osal_critical_enter(&s_sha_lock);
        sha_ll_set_mode(type);
        sha_ll_write_digest(type, state, words);
        sha_ll_fill_text_block(blocks, WORDS(DUNEOS_SHA_BLOCK_LEN));
        sha_ll_continue_block(type);
        while (sha_ll_busy()) { }  /* some 80 cycles; an engine that never ends trips the interrupt watchdog */
        sha_ll_read_digest(type, state, words);
        osal_critical_exit(&s_sha_lock);
    }
}
#endif

void duneos_hal_aes_open(void)
{
    LL_PERIPH_ATOMIC() {
        if (s_aes_users++ == 0) {
            aes_ll_enable_bus_clock(true);
            aes_ll_reset_register();
        }
    }
}

void duneos_hal_aes_close(void)
{
    static const uint32_t zero[WORDS(AES_256_KEY_BYTES)];
    osal_critical_enter(&s_aes_lock);
    (void)aes_ll_write_key((const uint8_t *)zero, WORDS(AES_256_KEY_BYTES));
    /* The last output has no register to write: a block of zeros under the zero key replaces it. */
    aes_ll_set_mode(ESP_AES_ENCRYPT, AES_256_KEY_BYTES);
    aes_ll_write_block((const uint8_t *)zero);
    aes_ll_start_transform();
    while (aes_ll_get_state() != ESP_AES_STATE_IDLE) { }
    osal_critical_exit(&s_aes_lock);
    LL_PERIPH_ATOMIC() {
        if (--s_aes_users == 0) aes_ll_enable_bus_clock(false);
    }
}

void duneos_hal_aes_block(const uint8_t *key, size_t key_len, bool decrypt, const uint8_t in[DUNEOS_AES_BLOCK_LEN],
                          uint8_t out[DUNEOS_AES_BLOCK_LEN])
{
    uint32_t block[AES_BLOCK_WORDS];  /* the ESP32's engine is fed and read by aligned words */
    memcpy(block, in, sizeof(block));
    osal_critical_enter(&s_aes_lock);
    aes_ll_set_mode(decrypt ? ESP_AES_DECRYPT : ESP_AES_ENCRYPT, (uint8_t)key_len);
    (void)aes_ll_write_key(key, WORDS(key_len));
    aes_ll_write_block((const uint8_t *)block);
    aes_ll_start_transform();
    while (aes_ll_get_state() != ESP_AES_STATE_IDLE) { }
    aes_ll_read_block(block);
    osal_critical_exit(&s_aes_lock);
    memcpy(out, block, sizeof(block));
    wipe(block, AES_BLOCK_WORDS);
}
