/* MEASURE-01 histogram and percentile arithmetic. */
#include <string.h>

#include "measure_hist.h"

void measure_hist_reset(measure_hist_t *h)
{
    memset(h, 0, sizeof(*h));
}

uint32_t measure_hist_bucket_of(uint32_t units)
{
    if (units < MEASURE_HIST_EXACT) return units;

    uint32_t e = 31u - (uint32_t)__builtin_clz(units);
    uint32_t sub = (units >> (e - 2u)) & (MEASURE_HIST_SUB - 1u);
    uint32_t b = MEASURE_HIST_EXACT + (e - 6u) * MEASURE_HIST_SUB + sub;
    return b < MEASURE_HIST_BUCKETS ? b : MEASURE_HIST_BUCKETS - 1u;
}

uint32_t measure_hist_bucket_upper(uint32_t bucket)
{
    if (bucket < MEASURE_HIST_EXACT) return bucket;
    if (bucket >= MEASURE_HIST_BUCKETS - 1u) return UINT32_MAX;

    uint32_t k = bucket - MEASURE_HIST_EXACT;
    uint32_t e = 6u + k / MEASURE_HIST_SUB;
    uint32_t sub = k % MEASURE_HIST_SUB;
    return ((MEASURE_HIST_SUB + sub + 1u) << (e - 2u)) - 1u;
}

void measure_hist_add(measure_hist_t *h, uint32_t units)
{
    h->counts[measure_hist_bucket_of(units)]++;
    h->n++;
    if (units > h->max) h->max = units;
}

uint32_t measure_hist_percentile(const measure_hist_t *h, uint32_t permille)
{
    if (h->n == 0) return 0;
    if (permille > 1000u) permille = 1000u;

    uint64_t rank = ((uint64_t)h->n * permille + 999u) / 1000u;
    if (rank == 0) rank = 1;

    uint64_t seen = 0;
    for (uint32_t b = 0; b < MEASURE_HIST_BUCKETS; b++) {
        seen += h->counts[b];
        if (seen >= rank) {
            uint32_t upper = measure_hist_bucket_upper(b);
            return upper < h->max ? upper : h->max;
        }
    }
    return h->max;
}

uint32_t measure_units_from_cycles(uint32_t cycles, uint32_t mhz)
{
    if (mhz == 0) return 0;
    uint64_t u = (uint64_t)cycles * MEASURE_UNITS_PER_US / mhz;
    return u > UINT32_MAX ? UINT32_MAX : (uint32_t)u;
}
