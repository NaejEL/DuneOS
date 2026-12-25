/*
 * MEASURE-01: the arithmetic that keeps a latency figure honest. Pure C, host-tested; measure.c
 * feeds it from interrupts and tasks.
 *
 *  - an absolute alarm schedule: the counter free-runs, each alarm is armed for a time computed by
 *    software, and an alarm served late says how late and how many scheduled slots it swallowed;
 *  - a single-producer queue that pairs every event with its own interrupt stamp, so the next event
 *    cannot overwrite the one a task is still working on;
 *  - the pairing of stimulus edges with the interrupt that served them;
 *  - clock conversions that do not depend on the CPU frequency, and the check of the CPU frequency
 *    itself against a clock that does not.
 */
#ifndef DUNEOS_MEASURE_SCHED_H
#define DUNEOS_MEASURE_SCHED_H

#include <stdbool.h>
#include <stdint.h>

/* Put on the definitions of what interrupts call (not on the declarations: the section attribute may be
 * given once): in IRAM on the target, so the interrupt never waits on a cache miss between
 * the stamp and the wake-up and the latency it measures is not its own. */
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#define MEASURE_HOT IRAM_ATTR
#else
#define MEASURE_HOT
#endif

typedef struct {
    uint64_t next;      /* the next alarm, strictly in the future by at least the margin */
    uint64_t late;      /* how long after its scheduled time this alarm was served */
    uint32_t missed;    /* scheduled slots that passed without an alarm of their own */
} measure_sched_t;

/* `alarm` is the time this alarm was scheduled for, `now` the free-running counter read when it was
 * served. Slots are `period` apart; one served `late` after its time swallowed late / period of the
 * slots after it, and the next one is armed for the first slot at least `margin` ahead of `now`. */
measure_sched_t measure_sched_next(uint64_t alarm, uint64_t now, uint32_t period, uint32_t margin);

/* ---- paired events -------------------------------------------------------------------------- */

#define MEASURE_EVQ_SLOTS 64u

typedef struct {
    uint64_t expected;  /* when the event was due (a schedule slot or the stimulus' own stamp) */
    uint64_t isr;       /* the clock read by the interrupt that served it */
    uint32_t missed;    /* slots swallowed with it */
    uint32_t flags;
} measure_ev_t;

#define MEASURE_EV_SKIP 1u  /* taken while a report ran: not to be counted */

typedef struct {
    measure_ev_t slot[MEASURE_EVQ_SLOTS];
    volatile uint32_t head;     /* written by the interrupt only */
    uint32_t tail;              /* written by the task only */
    uint32_t lost;              /* events overwritten before the task read them */
} measure_evq_t;

void measure_evq_reset(measure_evq_t *q);
void measure_evq_push(measure_evq_t *q, uint64_t expected, uint64_t isr, uint32_t missed,
                      uint32_t flags);

/* The events whose interrupt came no later than `t_task`, oldest first, up to `max`; each of them
 * woke the task that read `t_task`, so each is paired with its own interrupt stamp. Events stamped
 * after `t_task` stay queued for the next wake-up. */
uint32_t measure_evq_take(measure_evq_t *q, uint64_t t_task, measure_ev_t *out, uint32_t max);

/* ---- stimulus edges --------------------------------------------------------------------------- */

#define MEASURE_EDGE_HISTORY 8u

/* The interrupt for edge number `seq_now` (the stimulus' counter when it ran) has `last` as the
 * last edge already served. It serves the oldest unserved edge, `*first`; the others folded into it
 * (`*merged`) have no interrupt of their own and are not paired. With nothing unserved it reports
 * merged = 0 and the caller, which compares the two numbers first, ignores the interrupt. */
void measure_edge_pair(uint32_t seq_now, uint32_t last, uint32_t *first, uint32_t *merged);

/* ---- clocks ------------------------------------------------------------------------------------- */

/* Ticks of a clock counting `per_us` ticks a microsecond, in quarter microseconds. */
uint32_t measure_units_from_ticks(uint64_t ticks, uint32_t per_us);

/* Ticks to cycles of a CPU running at `mhz`. */
uint64_t measure_cycles_from_ticks(uint64_t ticks, uint32_t per_us, uint32_t mhz);

/* A 32-bit counter that wraps, folded into a 64-bit total: `*seen` is the last value read. */
uint64_t measure_acc32(uint64_t total, uint32_t now, uint32_t *seen);

/* The CPU frequency in tenths of a megahertz from `cycles` counted over `us` microseconds of a clock
 * that does not depend on it; 0 when `us` is 0. */
uint32_t measure_mhz_x10(uint64_t cycles, uint64_t us);

/* The measured frequency matches the expected one within 1 %. */
bool measure_mhz_ok(uint32_t measured_x10, uint32_t expected_mhz);

/* part/whole in tenths of a percent, 0 when whole is 0, never above 1000. */
uint32_t measure_pct_x10(uint64_t part, uint64_t whole);

#endif
