/*
 * IR-01 — RMT level runs -> LIRC mode2 samples, compiled from the SHIPPED
 * kernel/duneos_kernel/src/drivers/ir/ir_mode2.c.
 */

#include "ir_mode2.h"
#include "duneos/lirc_ioctl.h"
#include "tassert.h"

#include <stdint.h>

static size_t drain(ir_mode2_t *m, uint32_t *out, size_t max)
{
    return ir_mode2_pop(m, out, max);
}

static void test_active_low_polarity(void)
{
    uint32_t ring[16], out[16];
    ir_mode2_t m;
    ir_mode2_init(&m, ring, 16, true);
    ir_mode2_feed(&m, 0, 9000);
    ir_mode2_feed(&m, 1, 4500);
    ir_mode2_feed(&m, 0, 562);
    ir_mode2_end(&m, 15000);
    size_t n = drain(&m, out, 16);
    CHECK_INT(n, 4);
    CHECK_INT(out[0], LIRC_MODE2_PULSE | 9000);
    CHECK_INT(out[1], LIRC_MODE2_SPACE | 4500);
    CHECK_INT(out[2], LIRC_MODE2_PULSE | 562);
    CHECK_INT(out[3], LIRC_MODE2_TIMEOUT | 15000);
}

static void test_active_high_inverts(void)
{
    uint32_t ring[16], out[16];
    ir_mode2_t m;
    ir_mode2_init(&m, ring, 16, false);
    ir_mode2_feed(&m, 0, 9000);
    ir_mode2_feed(&m, 1, 4500);
    ir_mode2_end(&m, 15000);
    size_t n = drain(&m, out, 16);
    CHECK_INT(n, 3);
    CHECK_INT(out[0], LIRC_MODE2_SPACE | 9000);
    CHECK_INT(out[1], LIRC_MODE2_PULSE | 4500);
}

static void test_same_level_runs_merge(void)
{
    uint32_t ring[16], out[16];
    ir_mode2_t m;
    ir_mode2_init(&m, ring, 16, true);
    ir_mode2_feed(&m, 0, 300);
    ir_mode2_feed(&m, 0, 262);
    ir_mode2_feed(&m, 1, 1000);
    ir_mode2_feed(&m, 1, 687);
    ir_mode2_feed(&m, 0, 562);
    ir_mode2_end(&m, 15000);
    size_t n = drain(&m, out, 16);
    CHECK_INT(n, 4);
    CHECK_INT(out[0], LIRC_MODE2_PULSE | 562);
    CHECK_INT(out[1], LIRC_MODE2_SPACE | 1687);
    CHECK_INT(out[2], LIRC_MODE2_PULSE | 562);
}

static void test_zero_durations_are_ignored(void)
{
    uint32_t ring[16], out[16];
    ir_mode2_t m;
    ir_mode2_init(&m, ring, 16, true);
    ir_mode2_feed(&m, 0, 562);
    ir_mode2_feed(&m, 1, 0);
    ir_mode2_feed(&m, 0, 100);
    ir_mode2_end(&m, 15000);
    size_t n = drain(&m, out, 16);
    CHECK_INT(n, 2);
    CHECK_INT(out[0], LIRC_MODE2_PULSE | 662);
}

static void test_exactly_one_timeout_per_capture(void)
{
    uint32_t ring[32], out[32];
    ir_mode2_t m;
    ir_mode2_init(&m, ring, 32, true);
    for (int i = 0; i < 5; i++) {
        ir_mode2_feed(&m, 0, 562);
        ir_mode2_feed(&m, 1, 562);
    }
    ir_mode2_end(&m, 12000);
    ir_mode2_end(&m, 12000);
    size_t n = drain(&m, out, 32);
    int timeouts = 0;
    for (size_t i = 0; i < n; i++)
        if (LIRC_IS_TIMEOUT(out[i])) timeouts++;
    CHECK_INT(timeouts, 1);
    CHECK(n > 0 && LIRC_IS_TIMEOUT(out[n - 1]));
    CHECK_INT(LIRC_VALUE(out[n - 1]), 12000);

    ir_mode2_end(&m, 12000);
    CHECK_INT(ir_mode2_count(&m), 0);
}

static void test_duration_clamps_never_wraps(void)
{
    uint32_t ring[16], out[16];
    ir_mode2_t m;
    ir_mode2_init(&m, ring, 16, true);
    ir_mode2_feed(&m, 0, 0x01000005u);
    ir_mode2_feed(&m, 1, 0x00FFFFF0u);
    ir_mode2_feed(&m, 1, 0x00000100u);
    ir_mode2_end(&m, 15000);
    size_t n = drain(&m, out, 16);
    CHECK_INT(n, 3);
    CHECK_INT(out[0], LIRC_MODE2_PULSE | 0x00FFFFFFu);
    CHECK_INT(out[1], LIRC_MODE2_SPACE | 0x00FFFFFFu);
}

static void test_full_ring_reports_one_overflow(void)
{
    uint32_t ring[4], out[8];
    ir_mode2_t m;
    ir_mode2_init(&m, ring, 4, true);
    for (int i = 0; i < 10; i++) {
        ir_mode2_feed(&m, 0, 100 + (uint32_t)i);
        ir_mode2_feed(&m, 1, 200 + (uint32_t)i);
    }
    ir_mode2_end(&m, 15000);
    size_t n = drain(&m, out, 8);
    CHECK_INT(n, 4);
    CHECK_INT(out[0], LIRC_MODE2_PULSE | 100);
    CHECK_INT(out[1], LIRC_MODE2_SPACE | 200);
    CHECK_INT(out[2], LIRC_MODE2_PULSE | 101);
    CHECK_INT(out[3], LIRC_MODE2_OVERFLOW);
    int overflows = 0;
    for (size_t i = 0; i < n; i++)
        if (LIRC_IS_OVERFLOW(out[i])) overflows++;
    CHECK_INT(overflows, 1);

    /* The next frame starts clean once the reader has made room. */
    ir_mode2_feed(&m, 0, 562);
    ir_mode2_end(&m, 15000);
    n = drain(&m, out, 8);
    CHECK_INT(n, 2);
    CHECK_INT(out[0], LIRC_MODE2_PULSE | 562);
    CHECK_INT(out[1], LIRC_MODE2_TIMEOUT | 15000);
}

static void test_unread_samples_survive_a_full_ring(void)
{
    uint32_t ring[4], out[8];
    ir_mode2_t m;
    ir_mode2_init(&m, ring, 4, true);
    ir_mode2_feed(&m, 0, 1);
    ir_mode2_feed(&m, 1, 2);
    ir_mode2_end(&m, 3);
    CHECK_INT(ir_mode2_count(&m), 3);
    ir_mode2_feed(&m, 0, 7);
    ir_mode2_feed(&m, 1, 8);
    ir_mode2_end(&m, 9);
    size_t n = drain(&m, out, 8);
    CHECK_INT(n, 4);
    CHECK_INT(out[0], LIRC_MODE2_PULSE | 1);
    CHECK_INT(out[1], LIRC_MODE2_SPACE | 2);
    CHECK_INT(out[2], LIRC_MODE2_TIMEOUT | 3);
    CHECK_INT(out[3], LIRC_MODE2_OVERFLOW);
}

static void test_frames_into_a_full_ring_are_dropped_whole(void)
{
    uint32_t ring[4], out[8];
    ir_mode2_t m;
    ir_mode2_init(&m, ring, 4, true);
    ir_mode2_feed(&m, 0, 1);
    ir_mode2_feed(&m, 1, 2);
    ir_mode2_end(&m, 3);
    ir_mode2_feed(&m, 0, 7);
    ir_mode2_feed(&m, 1, 8);
    ir_mode2_end(&m, 9);
    CHECK_INT(ir_mode2_count(&m), 4);

    for (int frame = 0; frame < 2; frame++) {
        ir_mode2_feed(&m, 0, 40 + (uint32_t)frame);
        ir_mode2_feed(&m, 1, 50 + (uint32_t)frame);
        ir_mode2_feed(&m, 0, 60 + (uint32_t)frame);
        ir_mode2_end(&m, 70);
        CHECK(ir_mode2_count(&m) <= 4);
    }

    size_t n = drain(&m, out, 8);
    CHECK_INT(n, 4);
    CHECK_INT(out[0], LIRC_MODE2_PULSE | 1);
    CHECK_INT(out[1], LIRC_MODE2_SPACE | 2);
    CHECK_INT(out[2], LIRC_MODE2_TIMEOUT | 3);
    CHECK_INT(out[3], LIRC_MODE2_OVERFLOW);
    CHECK_INT(ir_mode2_count(&m), 0);

    ir_mode2_feed(&m, 0, 562);
    ir_mode2_end(&m, 70);
    n = drain(&m, out, 8);
    CHECK_INT(n, 2);
    CHECK_INT(out[0], LIRC_MODE2_PULSE | 562);
    CHECK_INT(out[1], LIRC_MODE2_TIMEOUT | 70);
}

/* The ring reaches cap - 1 on the flush of end() itself: the TIMEOUT becomes
 * the OVERFLOW, and once the reader drains, the next frame arrives whole. */
static void test_overflow_raised_by_end_does_not_drop_next_frame(void)
{
    uint32_t ring[4], out[8];
    ir_mode2_t m;
    ir_mode2_init(&m, ring, 4, true);
    ir_mode2_feed(&m, 0, 9000);
    ir_mode2_feed(&m, 1, 4500);
    ir_mode2_feed(&m, 0, 562);
    CHECK_INT(ir_mode2_count(&m), 2);
    ir_mode2_end(&m, 12000);
    size_t n = drain(&m, out, 8);
    CHECK_INT(n, 4);
    CHECK_INT(out[2], LIRC_MODE2_PULSE | 562);
    CHECK_INT(out[3], LIRC_MODE2_OVERFLOW);

    ir_mode2_feed(&m, 0, 2400);
    ir_mode2_feed(&m, 1, 600);
    ir_mode2_end(&m, 12000);
    n = drain(&m, out, 8);
    CHECK_INT(n, 3);
    CHECK_INT(out[0], LIRC_MODE2_PULSE | 2400);
    CHECK_INT(out[1], LIRC_MODE2_SPACE | 600);
    CHECK_INT(out[2], LIRC_MODE2_TIMEOUT | 12000);
}

static void test_two_instances_do_not_interact(void)
{
    uint32_t ring_a[16], ring_b[16], out[16];
    ir_mode2_t a, b;
    ir_mode2_init(&a, ring_a, 16, true);
    ir_mode2_init(&b, ring_b, 16, false);
    ir_mode2_feed(&a, 0, 9000);
    ir_mode2_feed(&b, 1, 300);
    ir_mode2_feed(&a, 1, 4500);
    ir_mode2_feed(&b, 0, 700);
    ir_mode2_feed(&a, 0, 562);
    ir_mode2_feed(&b, 1, 100);
    ir_mode2_end(&b, 32767);
    ir_mode2_end(&a, 15000);

    size_t n = drain(&a, out, 16);
    CHECK_INT(n, 4);
    CHECK_INT(out[0], LIRC_MODE2_PULSE | 9000);
    CHECK_INT(out[1], LIRC_MODE2_SPACE | 4500);
    CHECK_INT(out[2], LIRC_MODE2_PULSE | 562);
    CHECK_INT(out[3], LIRC_MODE2_TIMEOUT | 15000);

    n = drain(&b, out, 16);
    CHECK_INT(n, 4);
    CHECK_INT(out[0], LIRC_MODE2_PULSE | 300);
    CHECK_INT(out[1], LIRC_MODE2_SPACE | 700);
    CHECK_INT(out[2], LIRC_MODE2_PULSE | 100);
    CHECK_INT(out[3], LIRC_MODE2_TIMEOUT | 32767);
}

int main(void)
{
    test_active_low_polarity();
    test_active_high_inverts();
    test_same_level_runs_merge();
    test_zero_durations_are_ignored();
    test_exactly_one_timeout_per_capture();
    test_duration_clamps_never_wraps();
    test_full_ring_reports_one_overflow();
    test_unread_samples_survive_a_full_ring();
    test_frames_into_a_full_ring_are_dropped_whole();
    test_overflow_raised_by_end_does_not_drop_next_frame();
    test_two_instances_do_not_interact();
    return t_report("test_ir_mode2");
}
