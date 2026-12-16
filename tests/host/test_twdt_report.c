/*
 * kernel/duneos_kernel/src/twdt_report.c — the task-watchdog record (TWDT-01 D1),
 * compiled from the shipped source.
 */

#include <string.h>

#include "duneos/twdt_report.h"
#include "tassert.h"

static void sample(twdt_record_t *r)
{
    twdt_record_begin(r, 123456);
    twdt_record_add_starved(r, "IDLE0");
    twdt_record_set_cpu(r, 0, "launcher", 2, TWDT_NO_PRIO);
    twdt_record_set_cpu(r, 1, "IDLE1", 0, TWDT_NO_PRIO);
    twdt_record_seal(r);
}

static void test_record_roundtrip(void)
{
    twdt_record_t src, out;
    sample(&src);
    memset(&out, 0, sizeof out);
    CHECK(twdt_record_take(&src, &out));
    CHECK_INT(out.uptime_ms, 123456);
    CHECK_INT(out.n_starved, 1);
    CHECK_STR(out.starved[0], "IDLE0");
    CHECK_STR(out.running[0], "launcher");
    CHECK_INT(out.prio[0], 2);
    CHECK_STR(out.running[1], "IDLE1");
}

static void test_record_taken_once(void)
{
    twdt_record_t src, out;
    sample(&src);
    CHECK(twdt_record_take(&src, &out));
    CHECK(!twdt_record_take(&src, &out));
}

static void test_record_rejects_garbage(void)
{
    twdt_record_t src, out;

    sample(&src);
    src.magic ^= 1;
    CHECK(!twdt_record_take(&src, &out));

    sample(&src);
    src.running[0][0] = 'X';   /* a bit flipped under an intact magic */
    CHECK(!twdt_record_take(&src, &out));
    CHECK(!twdt_record_take(&src, &out));

    memset(&src, 0xA5, sizeof src);
    CHECK(!twdt_record_take(&src, &out));
    memset(&src, 0, sizeof src);
    CHECK(!twdt_record_take(&src, &out));
}

static void test_names_truncated(void)
{
    twdt_record_t r;
    twdt_record_begin(&r, 0);
    twdt_record_add_starved(&r, "a-task-name-much-longer-than-the-slot");
    CHECK_INT((int)strlen(r.starved[0]), TWDT_NAME_MAX - 1);
    CHECK_INT(r.starved[0][TWDT_NAME_MAX - 1], 0);

    for (int i = 0; i < 6; i++) twdt_record_add_starved(&r, "IDLE1");
    CHECK_INT(r.n_starved, TWDT_STARVED_MAX);

    twdt_record_set_cpu(&r, 2, "ignored", 1, 1);   /* no third CPU */
    twdt_record_set_cpu(&r, -1, "ignored", 1, 1);
    twdt_record_set_cpu(&r, 0, NULL, 1, TWDT_NO_PRIO);
    CHECK_STR(r.running[0], "");
}

static void test_line_format(void)
{
    twdt_record_t r;
    char line[TWDT_LINE_MAX];

    sample(&r);
    twdt_record_format(&r, line, sizeof line);
    CHECK_STR(line, "previous reset: task watchdog \xe2\x80\x94 starved: IDLE0; "
                    "CPU 0: 'launcher' prio 2; CPU 1: 'IDLE1' prio 0");

    twdt_record_begin(&r, 0);
    twdt_record_add_starved(&r, "IDLE0");
    twdt_record_add_starved(&r, "IDLE1");
    twdt_record_set_cpu(&r, 0, "test_hang", 2, 5);
    twdt_record_set_cpu(&r, 1, "IDLE1", 0, TWDT_NO_PRIO);
    twdt_record_format(&r, line, sizeof line);
    CHECK_STR(line, "previous reset: task watchdog \xe2\x80\x94 starved: IDLE0, IDLE1; "
                    "CPU 0: 'test_hang' prio 2/5; CPU 1: 'IDLE1' prio 0");

    /* A short buffer is cut and terminated, never overrun. */
    char small[20];
    twdt_record_format(&r, small, sizeof small);
    CHECK_INT((int)strlen(small), (int)sizeof small - 1);
}

int main(void)
{
    test_record_roundtrip();
    test_record_taken_once();
    test_record_rejects_garbage();
    test_names_truncated();
    test_line_format();
    return t_report("test_twdt_report");
}
