#pragma once

/*
 * The I2S master clock divider, pure arithmetic: source / (integer + numerator / denominator), the
 * nearest to `want_hz` with a denominator below `parts`. 0, or -1 when the ratio is outside
 * [2, integer_max). ESP-IDF's driver keeps the ratio above 1.99 for the same reason: the block does
 * not divide by less than 2.
 */

#include <stdint.h>

typedef struct {
    uint32_t integer;
    uint32_t numerator;
    uint32_t denominator;       /* 1 when the ratio is whole */
} ll_i2s_div_t;

static inline int ll_i2s_divider(uint32_t source_hz, uint32_t want_hz, uint32_t integer_max, uint32_t parts,
                                 ll_i2s_div_t *out)
{
    if (want_hz == 0 || source_hz / want_hz < 2u || source_hz / want_hz >= integer_max)
        return -1;
    uint32_t whole = source_hz / want_hz, rest = source_hz % want_hz;
    ll_i2s_div_t best = { whole, 0, 1 };
    uint64_t best_err = rest;           /* the error, times want_hz * denominator */
    for (uint32_t den = 2; den < parts && best_err; den++) {
        uint64_t scaled = (uint64_t)rest * den;
        uint32_t num = (uint32_t)((scaled + want_hz / 2u) / want_hz);
        uint64_t near = (uint64_t)num * want_hz;
        uint64_t err = near > scaled ? near - scaled : scaled - near;
        if (err * best.denominator < best_err * den) {
            best = (ll_i2s_div_t){ whole, num, den };
            best_err = err;
        }
    }
    if (best.numerator == best.denominator)
        best = (ll_i2s_div_t){ whole + 1u, 0, 1 };
    if (best.integer >= integer_max)
        return -1;
    *out = best;
    return 0;
}
