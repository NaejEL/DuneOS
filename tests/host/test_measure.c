/*
 * MEASURE-01: histogram percentiles, interrupt-off run tracking and the report lines, compiled
 * from the shipped sources under kernel/duneos_kernel/src/diag.
 */
#include <stdint.h>
#include <string.h>

#include "measure_fmt.h"
#include "measure_golden.h"
#include "measure_hist.h"
#include "measure_irq.h"
#include "measure_sched.h"
#include "tassert.h"

static void test_buckets(void)
{
    for (uint32_t v = 0; v < 64; v++) {
        CHECK_INT(measure_hist_bucket_of(v), v);
        CHECK_INT(measure_hist_bucket_upper(v), v);
    }
    CHECK_INT(measure_hist_bucket_of(64), 64);
    CHECK_INT(measure_hist_bucket_of(79), 64);
    CHECK_INT(measure_hist_bucket_of(80), 65);
    CHECK_INT(measure_hist_bucket_upper(64), 79);
    CHECK_INT(measure_hist_bucket_of(127), 67);
    CHECK_INT(measure_hist_bucket_upper(67), 127);
    CHECK_INT(measure_hist_bucket_of(128), 68);
    CHECK_INT(measure_hist_bucket_of(0xFFFFFFFFu), MEASURE_HIST_BUCKETS - 1);

    for (uint32_t v = 64; v < 200000; v += 7) {
        uint32_t b = measure_hist_bucket_of(v);
        CHECK(v <= measure_hist_bucket_upper(b));
        if (b > 64) CHECK(v > measure_hist_bucket_upper(b - 1));
    }
}

static void test_percentiles(void)
{
    measure_hist_t h;
    measure_hist_reset(&h);
    CHECK_INT(measure_hist_percentile(&h, 500), 0);

    for (uint32_t v = 1; v <= 100; v++) measure_hist_add(&h, v);
    CHECK_INT(h.n, 100);
    CHECK_INT(h.max, 100);
    CHECK_INT(measure_hist_percentile(&h, 500), 50);
    CHECK_INT(measure_hist_percentile(&h, 10), 1);
    /* 99 % of 100 samples is rank 99, inside the 96..111 bucket: its edge is capped at the max. */
    CHECK_INT(measure_hist_percentile(&h, 990), 100);
    CHECK_INT(measure_hist_percentile(&h, 1000), 100);
    CHECK_INT(measure_hist_percentile(&h, 5000), 100);
}

static void test_percentile_tail(void)
{
    measure_hist_t h;
    measure_hist_reset(&h);
    for (int i = 0; i < 9990; i++) measure_hist_add(&h, 20);
    for (int i = 0; i < 9; i++) measure_hist_add(&h, 40);
    measure_hist_add(&h, 4000);

    CHECK_INT(h.n, 10000);
    CHECK_INT(measure_hist_percentile(&h, 500), 20);
    CHECK_INT(measure_hist_percentile(&h, 990), 20);
    /* rank 9990 is the last 20; p99.9 stays there, the max is the single outlier. */
    CHECK_INT(measure_hist_percentile(&h, 999), 20);
    CHECK_INT(measure_hist_percentile(&h, 1000), 4000);
    CHECK_INT(h.max, 4000);
}

static void test_percentile_no_overflow(void)
{
    measure_hist_t h;
    measure_hist_reset(&h);
    h.counts[10] = 4000000000u;
    h.n = 4000000000u;
    h.max = 10;
    CHECK_INT(measure_hist_percentile(&h, 999), 10);
}

static void test_units(void)
{
    CHECK_INT(measure_units_from_cycles(160, 160), 4);
    CHECK_INT(measure_units_from_cycles(1600, 160), 40);
    CHECK_INT(measure_units_from_cycles(240, 240), 4);
    CHECK_INT(measure_units_from_cycles(100, 0), 0);
    CHECK_INT(measure_units_from_cycles(0xFFFFFFFFu, 1), UINT32_MAX);
}

static void test_ps_level(void)
{
    CHECK_INT(measure_irq_level_of_ps(0x00000020), 0);
    CHECK_INT(measure_irq_level_of_ps(0x00000021), 1);
    CHECK_INT(measure_irq_level_of_ps(0x00000023), 3);
    CHECK_INT(measure_irq_level_of_ps(0x00000010), 3);
    CHECK_INT(measure_irq_level_of_ps(0x00000011), 3);
    CHECK_INT(measure_irq_level_of_ps(0x00000015), 5);
    CHECK_INT(measure_irq_level_of_ps(0x00040020), 0);
}

static void test_run_length_and_top(void)
{
    measure_irq_t t;
    measure_irq_init(&t, 1, 6400, 160);

    uint32_t cc = 1000;
    measure_irq_feed(&t, cc, 0, 0x100); cc += 6400;
    measure_irq_feed(&t, cc, 1, 0x200); cc += 6400;
    measure_irq_feed(&t, cc, 3, 0x204); cc += 6400;
    measure_irq_feed(&t, cc, 1, 0x208); cc += 6400;
    measure_irq_feed(&t, cc, 0, 0x300); cc += 6400;
    CHECK_INT(t.runs, 1);
    CHECK_INT(t.top[0].samples, 3);
    CHECK_INT(t.top[0].len_cycles, 2 * 6400 + 6400);
    CHECK_INT(t.top[0].pc_first, 0x200);
    CHECK_INT(t.top[0].pc_last, 0x208);

    measure_irq_feed(&t, cc, 2, 0x400); cc += 6400;
    measure_irq_feed(&t, cc, 0, 0x300); cc += 6400;
    CHECK_INT(t.runs, 2);
    CHECK_INT(t.top[1].len_cycles, 6400);

    for (int r = 0; r < 6; r++) {
        for (int i = 0; i <= r; i++) { measure_irq_feed(&t, cc, 1, 0x500 + r); cc += 6400; }
        measure_irq_feed(&t, cc, 0, 0x300); cc += 6400;
    }
    CHECK_INT(t.runs, 8);
    CHECK_INT(t.top[0].samples, 6);
    CHECK_INT(t.top[1].samples, 5);
    CHECK_INT(t.top[2].samples, 4);
    CHECK_INT(t.top[3].samples, 3);
    CHECK_INT(t.lengths.n, 8);
}

static void test_below_threshold_is_not_a_run(void)
{
    measure_irq_t t;
    measure_irq_init(&t, 3, 1000, 160);
    uint32_t cc = 0;
    for (int i = 0; i < 20; i++) { measure_irq_feed(&t, cc, 1, 0x10); cc += 1000; }
    measure_irq_feed(&t, cc, 0, 0x10);
    CHECK_INT(t.runs, 0);
    CHECK_INT(t.top[0].len_cycles, 0);
}

static void test_counter_wrap(void)
{
    measure_irq_t t;
    measure_irq_init(&t, 1, 1000, 160);
    uint32_t cc = 0xFFFFFFFFu - 1500u;
    measure_irq_feed(&t, cc, 0, 1); cc += 1000;
    measure_irq_feed(&t, cc, 1, 2); cc += 1000;
    measure_irq_feed(&t, cc, 1, 3); cc += 1000;
    measure_irq_feed(&t, cc, 1, 4); cc += 1000;
    measure_irq_feed(&t, cc, 0, 5);
    CHECK_INT(t.runs, 1);
    CHECK_INT(t.top[0].len_cycles, 3000);
    CHECK_INT(t.gaps, 0);
}

static void test_gap_ends_a_run_and_is_counted(void)
{
    measure_irq_t t;
    measure_irq_init(&t, 1, 1000, 160);
    measure_irq_feed(&t, 0, 1, 1);
    measure_irq_feed(&t, 1000, 1, 2);
    measure_irq_feed(&t, 9000, 1, 3);
    CHECK_INT(t.gaps, 1);
    CHECK_INT(t.gap_max_cycles, 8000);
    CHECK_INT(t.runs, 0);
    measure_irq_feed(&t, 10000, 0, 4);
    CHECK_INT(t.runs, 1);
    CHECK_INT(t.top[0].samples, 1);
}

static void test_discontinuity_and_reset(void)
{
    measure_irq_t t;
    measure_irq_init(&t, 1, 1000, 160);
    measure_irq_feed(&t, 0, 1, 1);
    measure_irq_feed(&t, 1000, 1, 2);
    measure_irq_discontinuity(&t);
    measure_irq_feed(&t, 99999999u, 0, 3);
    CHECK_INT(t.runs, 0);
    CHECK_INT(t.gaps, 0);

    measure_irq_feed(&t, 100000000u, 1, 3);
    measure_irq_feed(&t, 100001000u, 0, 3);
    CHECK_INT(t.runs, 1);
    measure_irq_reset(&t);
    CHECK_INT(t.runs, 0);
    CHECK_INT(t.threshold, 1);
    CHECK_INT(t.period, 1000);
    CHECK_INT(t.mhz, 160);
}

static void test_fmt_us(void)
{
    char b[16];
    CHECK_INT(measure_fmt_us(b, sizeof(b), 0), 4);
    CHECK_STR(b, "0.00");
    measure_fmt_us(b, sizeof(b), 31);
    CHECK_STR(b, "7.75");
    measure_fmt_us(b, sizeof(b), 246);
    CHECK_STR(b, "61.50");
    CHECK_INT(measure_fmt_us(b, 3, 246), -1);
    CHECK_INT(b[2], 0);
}

static void test_golden_lines(void)
{
    char b[256];

    measure_fmt_begin(b, sizeof(b), 3, "m5stack-cardputer", 160, 2, 95, 40, "dump", true);
    CHECK_STR(b, GOLDEN_BEGIN);

    measure_hist_t h;
    measure_hist_reset(&h);
    for (int i = 0; i < 989; i++) measure_hist_add(&h, 31);
    for (int i = 0; i < 9; i++) measure_hist_add(&h, 76);
    for (int i = 0; i < 1; i++) measure_hist_add(&h, 155);
    measure_hist_add(&h, 246);
    measure_fmt_hist(b, sizeof(b), "timer_task", 0, &h);
    CHECK_STR(b, GOLDEN_HIST);

    measure_irq_t t;
    measure_irq_init(&t, 1, 6400, 160);
    t.top[0].len_cycles = 32000;
    t.top[0].samples = 5;
    t.top[0].pc_first = 0x403a0b12u;
    t.top[0].pc_last = 0x403a0b6eu;
    measure_fmt_irq_top(b, sizeof(b), 1, &t, 1);
    CHECK_STR(b, GOLDEN_TOP);
    CHECK_INT(measure_fmt_irq_top(b, sizeof(b), 1, &t, 0), -1);
    CHECK_INT(measure_fmt_irq_top(b, sizeof(b), 1, &t, 5), -1);

    measure_irq_init(&t, 1, 6400, 160);
    t.runs = 3;
    t.gaps = 1;
    t.gap_max_cycles = 40000;
    t.top[0].len_cycles = 32000;
    measure_hist_reset(&t.lengths);
    measure_hist_add(&t.lengths, 160);
    measure_hist_add(&t.lengths, 160);
    measure_hist_add(&t.lengths, 800);
    measure_fmt_irq(b, sizeof(b), 1, &t, 255, 40);
    CHECK_STR(b, GOLDEN_IRQ);

    measure_fmt_cpu(b, sizeof(b), 0, 20000000u, 18000000u, 400000u);
    CHECK_STR(b, GOLDEN_CPU);
    measure_fmt_work(b, sizeof(b), 1, 3036000000u, 3200000000u, 16000000u, 1000, 160);
    CHECK_STR(b, GOLDEN_WORK);
    measure_fmt_flash(b, sizeof(b), "erase", 4, 4096, 16384, 9, 1234000, 0);
    CHECK_STR(b, GOLDEN_FLASH);
    measure_fmt_end(b, sizeof(b), 41, 0);
    CHECK_STR(b, GOLDEN_END);
    measure_fmt_census_end(b, sizeof(b), 33, 0);
    CHECK_STR(b, GOLDEN_CENSUS_END);
    measure_fmt_clock(b, sizeof(b), 0, 240, 240, 2398, 200, 410, true, true);
    CHECK_STR(b, GOLDEN_CLOCK);
    measure_fmt_timer(b, sizeof(b), 1, 1013, 59000, 12, 3, 0, 2, 9);
    CHECK_STR(b, GOLDEN_TIMER);
    measure_fmt_gpio(b, sizeof(b), 500, 497, 3, 0, 380);
    CHECK_STR(b, GOLDEN_GPIO);
    measure_fmt_ownisr(b, sizeof(b), 0, 17, 4, 0);
    CHECK_STR(b, GOLDEN_OWNISR);
}

static void test_dropped_lines_and_dfs_are_said(void)
{
    char b[200];
    measure_fmt_end(b, sizeof(b), 60, 7);
    CHECK_STR(b, "measure: end lines=60 dropped=7");
    measure_fmt_begin(b, sizeof(b), 1, "m5stack-core", 160, 2, 5, 0, "auto", false);
    CHECK(strstr(b, "trigger=auto freq=dfs") != NULL);
    measure_fmt_clock(b, sizeof(b), 1, 160, 160, 1388, 200, 400, false, true);
    CHECK(strstr(b, "measured_mhz=138.8") != NULL);
    CHECK(strstr(b, "ok=0") != NULL);
    measure_fmt_cpu(b, sizeof(b), 0, 20000000u, 18000000u, MEASURE_NO_OWN);
    CHECK(strstr(b, "idle_floor") == NULL);
    measure_fmt_flash(b, sizeof(b), "write", 2, 100, 200, 3, MEASURE_NO_OWN, 5);
    CHECK(strstr(b, "stop_total_ms") == NULL);
    CHECK(strstr(b, "stops_lost=5") != NULL);
}

#define P 10130u
#define MARGIN 200u

static void test_sched_holdoff(void)
{
    uint64_t a = 5000000u;

    measure_sched_t s = measure_sched_next(a, a + 37, P, MARGIN);
    CHECK_INT(s.late, 37);
    CHECK_INT(s.missed, 0);
    CHECK_INT(s.next, a + P);

    /* 1.5 periods: the alarm was served 1.5 periods late and swallowed one slot. A counter that
     * reloads at each alarm would have read 0.5 period. */
    s = measure_sched_next(a, a + P + P / 2, P, MARGIN);
    CHECK_INT(s.late, P + P / 2);
    CHECK_INT(s.missed, 1);
    CHECK_INT(s.next, a + 2u * P);
    CHECK(s.late != (P + P / 2) % P);

    s = measure_sched_next(a, a + 2u * P + 3u * P / 10u, P, MARGIN);
    CHECK_INT(s.late, 2u * P + 3039u);
    CHECK_INT(s.missed, 2);
    CHECK_INT(s.next, a + 3u * P);

    s = measure_sched_next(a, a + 10u * P, P, MARGIN);
    CHECK_INT(s.late, 10u * P);
    CHECK_INT(s.missed, 10);
    CHECK_INT(s.next, a + 11u * P);

    /* served just before the next slot: it cannot be armed in time, so it counts as missed. */
    s = measure_sched_next(a, a + P - 100u, P, MARGIN);
    CHECK_INT(s.missed, 1);
    CHECK_INT(s.next, a + 2u * P);
    CHECK(s.next >= a + P - 100u + MARGIN);

    s = measure_sched_next(a, a - 5u, P, MARGIN);
    CHECK_INT(s.late, 0);
    CHECK_INT(s.next, a + P);

    s = measure_sched_next(a, a + 5u, 0, MARGIN);
    CHECK_INT(s.next, a);
}

static void test_sched_counts_every_slot(void)
{
    static const uint32_t holdoff[] = { 12, 0, 6000, 15195, 40, 23299, 101300, 7, 10129, 0 };
    uint64_t alarm = P, now_end = 0;
    uint64_t fired = 0, missed = 0;

    for (unsigned i = 0; i < sizeof(holdoff) / sizeof(holdoff[0]); i++) {
        uint64_t now = alarm + holdoff[i];
        measure_sched_t s = measure_sched_next(alarm, now, P, MARGIN);
        fired++;
        missed += s.missed;
        CHECK(s.next >= now + MARGIN);
        CHECK_INT((s.next - P) % P, 0);
        alarm = s.next;
        now_end = now;
    }
    /* every slot up to the last service is either an alarm of its own or counted as swallowed */
    CHECK_INT(fired + missed, alarm / P - 1u);
    CHECK(now_end < alarm);
}

static void test_sched_counter_beyond_32_bits(void)
{
    uint64_t a = 0xFFFFFF00ull;
    measure_sched_t s = measure_sched_next(a, 0x100000100ull, P, MARGIN);
    CHECK_INT(s.late, 0x200u);
    CHECK_INT(s.missed, 0);
    CHECK_INT(s.next, a + P);
}

static void test_events_are_paired_with_their_own_interrupt(void)
{
    static measure_evq_t q;
    measure_ev_t out[8];
    measure_evq_reset(&q);

    measure_evq_push(&q, 90, 100, 0, 0);
    measure_evq_push(&q, 190, 200, 0, 0);
    measure_evq_push(&q, 290, 300, 1, 0);

    /* the task started at 250: two interrupts woke it, the third is later and waits */
    CHECK_INT(measure_evq_take(&q, 250, out, 8), 2);
    CHECK_INT(out[0].isr, 100);
    CHECK_INT(out[0].expected, 90);
    CHECK_INT(out[1].isr, 200);
    CHECK_INT(out[1].expected, 190);
    CHECK_INT(measure_evq_take(&q, 250, out, 8), 0);
    CHECK_INT(measure_evq_take(&q, 410, out, 8), 1);
    CHECK_INT(out[0].isr, 300);
    CHECK_INT(out[0].missed, 1);
    CHECK_INT(q.lost, 0);

    measure_evq_push(&q, 1, 2, 0, MEASURE_EV_SKIP);
    CHECK_INT(measure_evq_take(&q, 500, out, 8), 1);
    CHECK_INT(out[0].flags, MEASURE_EV_SKIP);
}

static void test_event_queue_overrun_is_counted(void)
{
    static measure_evq_t q;
    static measure_ev_t out[MEASURE_EVQ_SLOTS + 8];
    measure_evq_reset(&q);

    for (uint32_t i = 0; i < MEASURE_EVQ_SLOTS + 6u; i++) measure_evq_push(&q, i, i + 1u, 0, 0);
    CHECK_INT(measure_evq_take(&q, 1000000u, out, MEASURE_EVQ_SLOTS + 8u), MEASURE_EVQ_SLOTS);
    CHECK_INT(q.lost, 6);
    CHECK_INT(out[0].expected, 6);
    CHECK_INT(out[MEASURE_EVQ_SLOTS - 1u].expected, MEASURE_EVQ_SLOTS + 5u);
}

static void test_edges_pair_with_the_interrupt_that_served_them(void)
{
    uint32_t first, merged;

    measure_edge_pair(5, 4, &first, &merged);
    CHECK_INT(first, 5);
    CHECK_INT(merged, 0);

    /* two edges came before the interrupt ran: it serves the oldest, the other is merged into it */
    measure_edge_pair(7, 5, &first, &merged);
    CHECK_INT(first, 6);
    CHECK_INT(merged, 1);

    measure_edge_pair(40, 10, &first, &merged);
    CHECK_INT(first, 40 - MEASURE_EDGE_HISTORY + 1u);
    CHECK_INT(merged, MEASURE_EDGE_HISTORY - 1u);

    measure_edge_pair(0xFFFFFFFFu + 3u, 0xFFFFFFFEu, &first, &merged);
    CHECK_INT(first, 0xFFFFFFFFu);
    CHECK_INT(merged, 3);

    measure_edge_pair(9, 9, &first, &merged);
    CHECK_INT(merged, 0);
}

/* Two cores whose cycle counters were never aligned: a stamp taken on one and subtracted from a stamp
 * taken on the other is the offset between them, not a latency. The shared clock has no offset. */
static void test_two_cores_with_different_cycle_offsets(void)
{
    const uint32_t mhz = 160, per_us = 10;
    const uint32_t off0 = 0x12345678u, off1 = 0xCAFE0000u;
    uint64_t t_set = 123456, t_task = t_set + 37; /* 3.7 us later, in 100 ns ticks */

    uint32_t cc0_set = (uint32_t)(measure_cycles_from_ticks(t_set, per_us, mhz) + off0);
    uint32_t cc1_task = (uint32_t)(measure_cycles_from_ticks(t_task, per_us, mhz) + off1);

    uint32_t mixed = measure_units_from_cycles(cc1_task - cc0_set, mhz);
    uint32_t shared = measure_units_from_ticks(t_task - t_set, per_us);

    CHECK_INT(shared, 14);
    CHECK(mixed != shared);
    CHECK(mixed > 1000000u);
}

static void test_clock_conversions(void)
{
    CHECK_INT(measure_units_from_ticks(10, 10), 4);
    CHECK_INT(measure_units_from_ticks(25, 10), 10);
    CHECK_INT(measure_units_from_ticks(1013u * 10u, 10), 1013u * 4u);
    CHECK_INT(measure_units_from_ticks(5, 0), 0);
    CHECK_INT(measure_units_from_ticks(0xFFFFFFFFFFull, 10), UINT32_MAX);
    CHECK_INT(measure_cycles_from_ticks(10, 10, 160), 160);
    CHECK_INT(measure_cycles_from_ticks(10, 10, 240), 240);
    CHECK_INT(measure_cycles_from_ticks(10, 0, 240), 0);
}

static void test_cycle_counter_wrap_in_totals(void)
{
    uint32_t seen = 0xFFFFFF00u;
    uint64_t total = 1000;
    total = measure_acc32(total, 0x100u, &seen);
    CHECK_INT(total, 1000 + 0x200u);
    CHECK_INT(seen, 0x100u);
    total = measure_acc32(total, 0x180u, &seen);
    CHECK_INT(total, 1000 + 0x200u + 0x80u);
}

static void test_cpu_clock_is_checked_against_a_clock_it_does_not_drive(void)
{
    CHECK_INT(measure_mhz_x10(160000000u, 1000000u), 1600);
    CHECK_INT(measure_mhz_x10(47960000u, 200000u), 2398);
    CHECK_INT(measure_mhz_x10(5, 0), 0);
    CHECK(measure_mhz_ok(1600, 160));
    CHECK(measure_mhz_ok(2398, 240));
    CHECK(!measure_mhz_ok(1600, 240));
    CHECK(!measure_mhz_ok(2400, 160));
    CHECK(!measure_mhz_ok(1580, 160));
    CHECK(measure_mhz_ok(1590, 160));
    CHECK(!measure_mhz_ok(1600, 0));
}

static void test_shares(void)
{
    CHECK_INT(measure_pct_x10(17, 1000), 17);
    CHECK_INT(measure_pct_x10(5, 0), 0);
    CHECK_INT(measure_pct_x10(2000, 1000), 1000);
}

static void test_task_and_intr_lines(void)
{
    char b[160];
    measure_fmt_task(b, sizeof(b), "wifi", 0, 23, 1520, 'B');
    CHECK_STR(b, GOLDEN_TASK);
    measure_fmt_task(b, sizeof(b), "a b=c", -1, 2, 0, 'R');
    CHECK_STR(b, "measure: task name=a_b_c core=any prio=2 cpu_ms=0 state=R");

    CHECK_INT(measure_intr_dump_core("CPU 1 interrupt status:\n"), 1);
    CHECK_INT(measure_intr_dump_core(" Int  Level  Type   Status\n"), -1);

    CHECK(measure_fmt_intr(b, sizeof(b), 1, "  7     1    Level  Shared: WIFI_MAC WIFI_BB \n") > 0);
    CHECK_STR(b, GOLDEN_INTR);
    CHECK(measure_fmt_intr(b, sizeof(b), 0, " 12     3    Edge   Used: GPIO\n") > 0);
    CHECK_STR(b, "measure: intr core=0 num=12 level=3 type=Edge src=GPIO");
    CHECK_INT(measure_fmt_intr(b, sizeof(b), 0, "  3     1    Level  Free\n"), 0);
    CHECK_INT(measure_fmt_intr(b, sizeof(b), 0, "  4     1    Level  Reserved\n"), 0);
    CHECK_INT(measure_fmt_intr(b, sizeof(b), 0, "Interrupts available for general use: 4\n"), 0);
    CHECK_INT(measure_fmt_intr(b, sizeof(b), 0, " Int  Level  Type   Status\n"), 0);
    CHECK_INT(measure_fmt_intr(b, 8, 0, " 12     3    Edge   Used: GPIO\n"), -1);
}

static void test_zero_wall_does_not_divide(void)
{
    char b[128];
    CHECK(measure_fmt_cpu(b, sizeof(b), 0, 0, 0, MEASURE_NO_OWN) > 0);
    CHECK(strstr(b, "idle_pct=0.0") != NULL);
    CHECK(measure_fmt_work(b, sizeof(b), 0, 100, 0, 0, 0, 160) > 0);
    CHECK(strstr(b, "usable_pct=0.0") != NULL);
}

int main(void)
{
    test_buckets();
    test_percentiles();
    test_percentile_tail();
    test_percentile_no_overflow();
    test_units();
    test_ps_level();
    test_run_length_and_top();
    test_below_threshold_is_not_a_run();
    test_counter_wrap();
    test_gap_ends_a_run_and_is_counted();
    test_discontinuity_and_reset();
    test_fmt_us();
    test_golden_lines();
    test_task_and_intr_lines();
    test_zero_wall_does_not_divide();
    test_dropped_lines_and_dfs_are_said();
    test_sched_holdoff();
    test_sched_counts_every_slot();
    test_sched_counter_beyond_32_bits();
    test_events_are_paired_with_their_own_interrupt();
    test_event_queue_overrun_is_counted();
    test_edges_pair_with_the_interrupt_that_served_them();
    test_two_cores_with_different_cycle_offsets();
    test_clock_conversions();
    test_cycle_counter_wrap_in_totals();
    test_cpu_clock_is_checked_against_a_clock_it_does_not_drive();
    test_shares();
    return t_report("test_measure");
}
