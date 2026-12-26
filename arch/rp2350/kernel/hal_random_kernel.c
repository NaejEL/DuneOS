/*
 * The RP2350's random generator (datasheet 12.12), read raw as the pico-sdk does: one bit of the ring oscillator a
 * cycle, without the block's own filters, which can take for ever. SHA-256 makes 256 bits of ROUNDS x 192 raw ones.
 */
#include <string.h>

#include "duneos/hal_random.h"
#include "duneos/hal_time.h"
#include "duneos/osal.h"
#include "duneos/sha256.h"
#include "rp2350_hal.h"

#include "hardware/regs/addressmap.h"
#include "hardware/regs/resets.h"
#include "hardware/regs/trng.h"

#define REG(off)  RP2350_REG(TRNG_BASE + (off))
#define WORDS     6u
#define ROUNDS    8u
#define ALL       0xFFFFFFFFu
#define WAIT_US   1000u

static osal_spinlock_t s_mux = OSAL_SPINLOCK_INIT;

static void sample(uint32_t out[WORDS])
{
    osal_critical_enter(&s_mux);
    rp2350_unreset(RESETS_RESET_TRNG_BITS);
    REG(TRNG_SAMPLE_CNT1_OFFSET) = 0u;
    REG(TRNG_TRNG_DEBUG_CONTROL_OFFSET) = ALL;
    REG(TRNG_RND_SOURCE_ENABLE_OFFSET) = ALL;
    REG(TRNG_RNG_ICR_OFFSET) = ALL;
    uint64_t end = duneos_hal_monotonic_us() + WAIT_US;
    while (REG(TRNG_TRNG_BUSY_OFFSET) && duneos_hal_monotonic_us() < end) {
    }
    for (unsigned i = 0; i < WORDS; i++) out[i] = REG(TRNG_EHR_DATA0_OFFSET + 4u * i);
    osal_critical_exit(&s_mux);
}

void duneos_hal_random_fill(void *buf, size_t len)
{
    uint8_t *out = buf;
    while (len) {
        struct { uint32_t raw[ROUNDS][WORDS]; uint64_t now; } in;
        uint8_t digest[SHA256_DIGEST_LEN];
        for (unsigned i = 0; i < ROUNDS; i++) sample(in.raw[i]);
        in.now = duneos_hal_monotonic_us();
        sha256_ctx_t sha;
        sha256_init(&sha);
        sha256_update(&sha, &in, sizeof(in));
        sha256_final(&sha, digest);
        size_t n = len < sizeof(digest) ? len : sizeof(digest);
        memcpy(out, digest, n);
        out += n;
        len -= n;
    }
}
