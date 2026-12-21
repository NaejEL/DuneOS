#pragma once

/*
 * The worst case of each phase of the control loop over one run, in microseconds. Header-only so the
 * host suite compiles what the app ships. The thread owns the record while it runs; the app reads
 * it after the join.
 */

#include <stdint.h>
#include <stdio.h>

typedef struct {
    uint32_t wake;    /* actual wake minus the clock_nanosleep deadline */
    uint32_t mu;      /* wait on the shared mutex */
    uint32_t imu;     /* IMU read */
    uint32_t base;    /* base read */
    uint32_t write;   /* motor write */
} bala_loopstat_t;

static inline void bala_loopstat_max(uint32_t *slot, uint32_t v)
{
    if (v > *slot) *slot = v;
}

/* `later - earlier` over a wrapping microsecond counter; 0 when `later` is behind. */
static inline uint32_t bala_loopstat_span(uint32_t earlier, uint32_t later)
{
    uint32_t d = later - earlier;
    return d > 0x80000000u ? 0u : d;
}

/* One call site per phase in the loop would inline the compare and the wrap four times over; the
 * exec pool of the plain ESP32 has no bytes to spare for it. */
__attribute__((noinline, unused)) static void bala_loopstat_note(uint32_t *slot, uint32_t earlier,
                                                         uint32_t later)
{
    bala_loopstat_max(slot, bala_loopstat_span(earlier, later));
}

/* The widest line (six 10-digit fields) and its NUL. */
#define BALA_LOOP_LINE_BYTES 120

static inline int bala_loopstat_format(char *out, size_t cap, const bala_loopstat_t *s, uint32_t overruns)
{
    return snprintf(out, cap, "bala: loop max wake=%u mu=%u imu=%u base=%u write=%u overruns=%u",
                    (unsigned)s->wake, (unsigned)s->mu, (unsigned)s->imu, (unsigned)s->base,
                    (unsigned)s->write, (unsigned)overruns);
}
