/*
 * The control loop's per-phase worst cases and the line bala logs at stop (apps/user/bala/bala_loopstat.h).
 */
#include "bala_loopstat.h"
#include "tassert.h"

static void test_max_keeps_the_worst(void)
{
    bala_loopstat_t s = {0};
    bala_loopstat_max(&s.wake, 120);
    bala_loopstat_max(&s.wake, 63143);
    bala_loopstat_max(&s.wake, 900);
    CHECK_INT(s.wake, 63143);
    CHECK_INT(s.mu, 0);
}

static void test_span_wraps_and_never_goes_negative(void)
{
    CHECK_INT(bala_loopstat_span(100, 350), 250);
    CHECK_INT(bala_loopstat_span(0xFFFFFF00u, 0x00000100u), 0x200);
    CHECK_INT(bala_loopstat_span(500, 400), 0);
}

static void test_note_records_the_span_of_a_phase(void)
{
    bala_loopstat_t s = {0};
    bala_loopstat_note(&s.imu, 1000, 1800);
    bala_loopstat_note(&s.imu, 5000, 5100);
    bala_loopstat_note(&s.imu, 0xFFFFFFF0u, 0x10u);
    CHECK_INT(s.imu, 800);
}

static void test_line_names_every_phase(void)
{
    bala_loopstat_t s = { .wake = 63143, .mu = 12, .imu = 1800, .base = 900, .write = 700 };
    char b[128];
    int n = bala_loopstat_format(b, sizeof(b), &s, 115);
    CHECK(n > 0 && (size_t)n < sizeof(b));
    CHECK_STR(b, "bala: loop max wake=63143 mu=12 imu=1800 base=900 write=700 overruns=115");
}

/* bala.c formats the stop line into char loop[BALA_LOOP_LINE_BYTES]. */
static void test_the_widest_line_fits_the_stop_buffer(void)
{
    bala_loopstat_t s = { UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX };
    char b[256];
    int n = bala_loopstat_format(b, sizeof(b), &s, UINT32_MAX);
    CHECK(n > 0 && (size_t)n + 1 <= BALA_LOOP_LINE_BYTES);
    CHECK_INT((size_t)n + 1, 113);
}

static void test_static_cost_is_bounded(void)
{
    CHECK(sizeof(bala_loopstat_t) + sizeof(uint32_t) <= 32);
}

int main(void)
{
    test_max_keeps_the_worst();
    test_span_wraps_and_never_goes_negative();
    test_note_records_the_span_of_a_phase();
    test_line_names_every_phase();
    test_the_widest_line_fits_the_stop_buffer();
    test_static_cost_is_bounded();
    return t_report("test_bala_loopstat");
}
