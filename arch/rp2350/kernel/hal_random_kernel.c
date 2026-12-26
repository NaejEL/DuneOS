/* The RP2350's true random generator (datasheet 12.12): 192 bits a round, the block's own health tests on. */
#include <string.h>

#include "duneos/hal_random.h"
#include "duneos/osal.h"
#include "rp2350_hal.h"

#include "hardware/regs/addressmap.h"
#include "hardware/regs/resets.h"
#include "hardware/regs/trng.h"

#define REG(off)       RP2350_REG(TRNG_BASE + (off))
#define SAMPLE_CYCLES  50u
#define ERRORS         0xEu   /* autocorrelation, CRNGT, von Neumann */

static osal_spinlock_t s_mux = OSAL_SPINLOCK_INIT;
static bool            s_on;

static void start(void)
{
    if (!s_on) rp2350_unreset(RESETS_RESET_TRNG_BITS);
    s_on = true;
    REG(TRNG_RNG_ICR_OFFSET) = 0xFu;
    REG(TRNG_SAMPLE_CNT1_OFFSET) = SAMPLE_CYCLES;
    REG(TRNG_RND_SOURCE_ENABLE_OFFSET) = 1u;
}

static void round192(uint32_t out[6])
{
    start();
    while (!(REG(TRNG_RNG_ISR_OFFSET) & TRNG_RNG_ISR_EHR_VALID_BITS)) {
        if (REG(TRNG_RNG_ISR_OFFSET) & ERRORS) {
            REG(TRNG_RND_SOURCE_ENABLE_OFFSET) = 0u;
            start();
        }
    }
    for (unsigned i = 0; i < 6u; i++) out[i] = REG(TRNG_EHR_DATA0_OFFSET + 4u * i);
    REG(TRNG_RND_SOURCE_ENABLE_OFFSET) = 0u;
}

void duneos_hal_random_fill(void *buf, size_t len)
{
    uint8_t *out = buf;
    while (len) {
        uint32_t r[6];
        osal_critical_enter(&s_mux);
        round192(r);
        osal_critical_exit(&s_mux);
        size_t n = len < sizeof(r) ? len : sizeof(r);
        memcpy(out, r, n);
        out += n;
        len -= n;
    }
}
