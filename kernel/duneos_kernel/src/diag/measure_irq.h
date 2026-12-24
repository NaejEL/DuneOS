/*
 * MEASURE-01: runs of samples taken with interrupts masked. A level-5 interrupt (the sampler)
 * stamps every period the cycle counter, the interrupted code's PS and its PC; this tracker turns
 * the stream into the longest runs of consecutive samples at or above a mask level. Pure C,
 * host-tested; the stream is fed by one task per core, so nothing here is shared.
 *
 * A run of n samples lasted between (n-1) and (n+1) periods. The reported length is
 * (last - first) + one period.
 */
#ifndef DUNEOS_MEASURE_IRQ_H
#define DUNEOS_MEASURE_IRQ_H

#include <stdbool.h>
#include <stdint.h>

#include "measure_hist.h"

#define MEASURE_IRQ_TOP 4u

/* Xtensa PS: INTLEVEL is bits 3..0, EXCM is bit 4 and masks up to XCHAL_EXCM_LEVEL (3). */
#define MEASURE_PS_INTLEVEL_MASK 0x0Fu
#define MEASURE_PS_EXCM          0x10u
#define MEASURE_EXCM_LEVEL       3u

typedef struct {
    uint32_t len_cycles;
    uint32_t pc_first;
    uint32_t pc_last;
    uint32_t samples;
} measure_irq_run_t;

typedef struct {
    uint32_t threshold;
    uint32_t period;
    uint32_t mhz;
    bool     in_run;
    bool     have_prev;
    uint32_t prev_cc;
    uint32_t first_cc;
    uint32_t last_cc;
    uint32_t first_pc;
    uint32_t last_pc;
    uint32_t n;
    uint32_t runs;
    uint32_t gaps;
    uint32_t gap_max_cycles;
    measure_irq_run_t top[MEASURE_IRQ_TOP];
    measure_hist_t    lengths;
} measure_irq_t;

/* The mask level of the code a sample interrupted. */
uint32_t measure_irq_level_of_ps(uint32_t ps);

void measure_irq_init(measure_irq_t *t, uint32_t threshold, uint32_t period_cycles, uint32_t mhz);
void measure_irq_feed(measure_irq_t *t, uint32_t cycles, uint32_t level, uint32_t pc);

/* The sampler's ring overflowed or restarted: the stream is not continuous across this call. */
void measure_irq_discontinuity(measure_irq_t *t);

/* Drop the figures, keep the configuration. */
void measure_irq_reset(measure_irq_t *t);

#endif
