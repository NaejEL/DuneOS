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

    measure_fmt_begin(b, sizeof(b), 3, "m5stack-cardputer", 160, 2, 95, 40);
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
    measure_fmt_irq(b, sizeof(b), 1, &t, 255);
    CHECK_STR(b, GOLDEN_IRQ);

    measure_fmt_cpu(b, sizeof(b), 0, 20000000u, 18000000u);
    CHECK_STR(b, GOLDEN_CPU);
    measure_fmt_work(b, sizeof(b), 1, 3036000000u, 20000000u, 1000, 160);
    CHECK_STR(b, GOLDEN_WORK);
    measure_fmt_flash(b, sizeof(b), "erase", 4, 4096, 16384, 9, 1234000);
    CHECK_STR(b, GOLDEN_FLASH);
    measure_fmt_end(b, sizeof(b));
    CHECK_STR(b, GOLDEN_END);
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
    CHECK(measure_fmt_cpu(b, sizeof(b), 0, 0, 0) > 0);
    CHECK(strstr(b, "idle_pct=0.0") != NULL);
    CHECK(measure_fmt_work(b, sizeof(b), 0, 100, 0, 0, 160) > 0);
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
    return t_report("test_measure");
}
