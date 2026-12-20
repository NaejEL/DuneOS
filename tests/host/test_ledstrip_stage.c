/* LED-RING-01 amendment B5: the per-stage line of `ledbench frames`. */
#include "tassert.h"
#include "duneos/ledstrip_stage.h"

#include <string.h>

static void test_format_means(void)
{
    ledstrip_stage_t s;
    char buf[160];
    memset(&s, 0, sizeof(s));
    ledstrip_stage_add(&s, 10, 30, 520);
    ledstrip_stage_add(&s, 11, 31, 521);
    s.loop_ns = 2u * 700000u;
    ledstrip_stage_format(buf, sizeof(buf), &s);
    CHECK(strcmp(buf, "ledstrip stages frames=2 emit_us=10.5 queue_us=30.5 wait_us=520.5 loop_us=700.0") == 0);
}

static void test_empty_run_is_zero(void)
{
    ledstrip_stage_t s;
    char buf[160];
    memset(&s, 0, sizeof(s));
    ledstrip_stage_format(buf, sizeof(buf), &s);
    CHECK(strcmp(buf, "ledstrip stages frames=0 emit_us=0.0 queue_us=0.0 wait_us=0.0 loop_us=0.0") == 0);
}

static void test_no_overflow_on_long_runs(void)
{
    ledstrip_stage_t s;
    char buf[160];
    memset(&s, 0, sizeof(s));
    for (unsigned i = 0; i < 100000; i++) ledstrip_stage_add(&s, 65535, 65535, 65535);
    s.loop_ns = 100000ull * 1000000ull;
    ledstrip_stage_format(buf, sizeof(buf), &s);
    CHECK(strstr(buf, "emit_us=65535.0") != NULL);
    CHECK(strstr(buf, "loop_us=1000.0") != NULL);
}

int main(void)
{
    test_format_means();
    test_empty_run_is_zero();
    test_no_overflow_on_long_runs();
    return t_report("test_ledstrip_stage");
}
