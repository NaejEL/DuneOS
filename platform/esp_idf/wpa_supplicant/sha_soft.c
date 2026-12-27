/* duneos/hal_crypto.h's SHA half in software, for the plain ESP32, whose engine cannot load a state: hostap's SHA-1
 * and lib/sha256. */
#include "utils/includes.h"
#include "utils/common.h"
#include "crypto/sha1_i.h"

#include "duneos/hal_crypto.h"
#include "duneos/sha256.h"

void duneos_hal_sha_open(void) { }
void duneos_hal_sha_close(void) { }

static void swap(uint32_t *to, const uint32_t *from, size_t words)
{
    for (size_t i = 0; i < words; i++) to[i] = __builtin_bswap32(from[i]);
}

void duneos_hal_sha_blocks(duneos_sha_t alg, uint32_t *state, const uint32_t *blocks, size_t count)
{
    const uint8_t *data = (const uint8_t *)blocks;
    if (alg == DUNEOS_SHA1) {
        u32 h[DUNEOS_SHA1_LEN / sizeof(u32)];
        swap(h, state, ARRAY_SIZE(h));
        for (; count > 0; count--, data += DUNEOS_SHA_BLOCK_LEN) SHA1Transform(h, data);
        swap(state, h, ARRAY_SIZE(h));
        forced_memzero(h, sizeof(h));
        return;
    }
    sha256_ctx_t c = { 0 };  /* no bytes pending: update compresses whole blocks and copies nothing */
    swap(c.state, state, ARRAY_SIZE(c.state));
    sha256_update(&c, data, count * DUNEOS_SHA_BLOCK_LEN);
    swap(state, c.state, ARRAY_SIZE(c.state));
    forced_memzero(&c, sizeof(c));
}
