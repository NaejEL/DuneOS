/* MEASURE-01 schedule, pairing and clock arithmetic. */
#include <string.h>

#include "measure_sched.h"

MEASURE_HOT measure_sched_t measure_sched_next(uint64_t alarm, uint64_t now, uint32_t period, uint32_t margin)
{
    measure_sched_t s = { .next = alarm, .late = 0, .missed = 0 };
    if (period == 0) return s;

    s.late = now > alarm ? now - alarm : 0;
    uint64_t skipped = s.late / period;
    s.next = alarm + (skipped + 1u) * period;
    while (s.next < now + margin) {
        s.next += period;
        skipped++;
    }
    s.missed = skipped > UINT32_MAX ? UINT32_MAX : (uint32_t)skipped;
    return s;
}

void measure_evq_reset(measure_evq_t *q)
{
    memset(q, 0, sizeof(*q));
}

MEASURE_HOT void measure_evq_push(measure_evq_t *q, uint64_t expected, uint64_t isr, uint32_t missed,
                      uint32_t flags)
{
    uint32_t h = q->head;
    measure_ev_t *e = &q->slot[h % MEASURE_EVQ_SLOTS];
    e->expected = expected;
    e->isr = isr;
    e->missed = missed;
    e->flags = flags;
    __atomic_store_n(&q->head, h + 1u, __ATOMIC_RELEASE);
}

uint32_t measure_evq_take(measure_evq_t *q, uint64_t t_task, measure_ev_t *out, uint32_t max)
{
    uint32_t n = 0;
    while (n < max) {
        uint32_t h = __atomic_load_n(&q->head, __ATOMIC_ACQUIRE);
        if (h - q->tail > MEASURE_EVQ_SLOTS) {
            q->lost += h - MEASURE_EVQ_SLOTS - q->tail;
            q->tail = h - MEASURE_EVQ_SLOTS;
        }
        if (q->tail == h) break;

        measure_ev_t e = q->slot[q->tail % MEASURE_EVQ_SLOTS];
        uint32_t h2 = __atomic_load_n(&q->head, __ATOMIC_ACQUIRE);
        if (h2 - q->tail > MEASURE_EVQ_SLOTS) {
            q->lost++;
            q->tail++;
            continue;
        }
        if (e.isr > t_task) break;
        out[n++] = e;
        q->tail++;
    }
    return n;
}

MEASURE_HOT void measure_edge_pair(uint32_t seq_now, uint32_t last, uint32_t *first, uint32_t *merged)
{
    uint32_t unserved = seq_now - last;
    if (unserved == 0) {
        *first = seq_now;
        *merged = 0;
        return;
    }
    if (unserved > MEASURE_EDGE_HISTORY) unserved = MEASURE_EDGE_HISTORY;
    *first = seq_now - unserved + 1u;
    *merged = unserved - 1u;
}

uint32_t measure_units_from_ticks(uint64_t ticks, uint32_t per_us)
{
    if (per_us == 0) return 0;
    uint64_t u = ticks * 4u / per_us;
    return u > UINT32_MAX ? UINT32_MAX : (uint32_t)u;
}

uint64_t measure_cycles_from_ticks(uint64_t ticks, uint32_t per_us, uint32_t mhz)
{
    if (per_us == 0) return 0;
    return ticks * mhz / per_us;
}

uint64_t measure_acc32(uint64_t total, uint32_t now, uint32_t *seen)
{
    total += (uint32_t)(now - *seen);
    *seen = now;
    return total;
}

uint32_t measure_mhz_x10(uint64_t cycles, uint64_t us)
{
    if (us == 0) return 0;
    uint64_t v = (cycles * 10u + us / 2u) / us;
    return v > UINT32_MAX ? UINT32_MAX : (uint32_t)v;
}

bool measure_mhz_ok(uint32_t measured_x10, uint32_t expected_mhz)
{
    if (expected_mhz == 0) return false;
    uint64_t want = (uint64_t)expected_mhz * 10u;
    uint64_t lo = want * 99u / 100u, hi = want * 101u / 100u;
    return measured_x10 >= lo && measured_x10 <= hi;
}

uint32_t measure_pct_x10(uint64_t part, uint64_t whole)
{
    if (whole == 0) return 0;
    uint64_t v = part * 1000u / whole;
    return v > 1000u ? 1000u : (uint32_t)v;
}
