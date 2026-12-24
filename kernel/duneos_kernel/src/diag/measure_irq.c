/* MEASURE-01 interrupt-off run tracking. */
#include <string.h>

#include "measure_irq.h"

uint32_t measure_irq_level_of_ps(uint32_t ps)
{
    uint32_t level = ps & MEASURE_PS_INTLEVEL_MASK;
    if ((ps & MEASURE_PS_EXCM) && level < MEASURE_EXCM_LEVEL) level = MEASURE_EXCM_LEVEL;
    return level;
}

void measure_irq_reset(measure_irq_t *t)
{
    uint32_t threshold = t->threshold;
    uint32_t period = t->period;
    uint32_t mhz = t->mhz;
    memset(t, 0, sizeof(*t));
    t->threshold = threshold;
    t->period = period;
    t->mhz = mhz;
}

void measure_irq_init(measure_irq_t *t, uint32_t threshold, uint32_t period_cycles, uint32_t mhz)
{
    memset(t, 0, sizeof(*t));
    t->threshold = threshold;
    t->period = period_cycles;
    t->mhz = mhz;
}

static void insert_top(measure_irq_t *t, const measure_irq_run_t *run)
{
    uint32_t at = MEASURE_IRQ_TOP;
    for (uint32_t i = 0; i < MEASURE_IRQ_TOP; i++) {
        if (run->len_cycles > t->top[i].len_cycles) { at = i; break; }
    }
    if (at == MEASURE_IRQ_TOP) return;
    for (uint32_t i = MEASURE_IRQ_TOP - 1u; i > at; i--) t->top[i] = t->top[i - 1u];
    t->top[at] = *run;
}

static void close_run(measure_irq_t *t)
{
    if (!t->in_run) return;
    measure_irq_run_t run = {
        .len_cycles = (t->last_cc - t->first_cc) + t->period,
        .pc_first = t->first_pc,
        .pc_last = t->last_pc,
        .samples = t->n,
    };
    t->runs++;
    measure_hist_add(&t->lengths, measure_units_from_cycles(run.len_cycles, t->mhz));
    insert_top(t, &run);
    t->in_run = false;
    t->n = 0;
}

void measure_irq_discontinuity(measure_irq_t *t)
{
    t->in_run = false;
    t->n = 0;
    t->have_prev = false;
}

void measure_irq_feed(measure_irq_t *t, uint32_t cycles, uint32_t level, uint32_t pc)
{
    if (t->have_prev) {
        uint32_t delta = cycles - t->prev_cc;
        if (t->period != 0 && delta > 3u * t->period) {
            t->gaps++;
            if (delta > t->gap_max_cycles) t->gap_max_cycles = delta;
            t->in_run = false;
            t->n = 0;
        }
    }
    t->have_prev = true;
    t->prev_cc = cycles;

    if (level >= t->threshold) {
        if (!t->in_run) {
            t->in_run = true;
            t->first_cc = cycles;
            t->first_pc = pc;
            t->n = 0;
        }
        t->last_cc = cycles;
        t->last_pc = pc;
        t->n++;
    } else {
        close_run(t);
    }
}
