/*
 * MEASURE-01: a fixed-size histogram of latencies, in units of a quarter microsecond, and the
 * percentiles read from it. Pure C, host-tested; the measurement build feeds it from interrupts'
 * hand-over code, so add() takes no lock and is for one writer per histogram.
 */
#ifndef DUNEOS_MEASURE_HIST_H
#define DUNEOS_MEASURE_HIST_H

#include <stdint.h>

/* Values 0..63 have a bucket each; above that, four buckets per octave up to 2^30 units. */
#define MEASURE_HIST_EXACT    64u
#define MEASURE_HIST_SUB      4u
#define MEASURE_HIST_OCTAVES  24u
#define MEASURE_HIST_BUCKETS  (MEASURE_HIST_EXACT + MEASURE_HIST_OCTAVES * MEASURE_HIST_SUB)

#define MEASURE_UNITS_PER_US  4u

typedef struct {
    uint32_t n;
    uint32_t max;
    uint32_t counts[MEASURE_HIST_BUCKETS];
} measure_hist_t;

void     measure_hist_reset(measure_hist_t *h);
void     measure_hist_add(measure_hist_t *h, uint32_t units);
uint32_t measure_hist_bucket_of(uint32_t units);
uint32_t measure_hist_bucket_upper(uint32_t bucket);

/* The smallest value at or above which `permille`/1000 of the samples lie below: the upper edge
 * of the bucket holding that rank, never above the largest sample. 0 when empty. */
uint32_t measure_hist_percentile(const measure_hist_t *h, uint32_t permille);

/* Cycles of a clock running at `mhz` megahertz, in quarter microseconds. */
uint32_t measure_units_from_cycles(uint32_t cycles, uint32_t mhz);

#endif
