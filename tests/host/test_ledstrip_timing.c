/* LED-01 AC5: the strip bit timing, from the shipped lib/ledstrip source. */
#include "tassert.h"
#include "duneos/ledstrip_core.h"

#include <errno.h>
#include <stdlib.h>

static long ns_of(uint32_t ticks, uint32_t res_hz)
{
    return (long)(((double)ticks * 1e9) / res_hz + 0.5);
}

static void near_ns(long got, long want)
{
    CHECK(labs(got - want) <= 150);
}

static void test_timing_at(ledstrip_chip_t chip, uint32_t res_hz)
{
    ledstrip_timing_t t;
    CHECK_INT(ledstrip_timing(chip, res_hz, &t), 0);

    long t0h = ns_of(t.t0h, res_hz), t0l = ns_of(t.t0l, res_hz);
    long t1h = ns_of(t.t1h, res_hz), t1l = ns_of(t.t1l, res_hz);
    if (chip == LEDSTRIP_CHIP_WS2812) {
        near_ns(t0h, 400); near_ns(t1h, 800); near_ns(t0l, 850); near_ns(t1l, 450);
        CHECK(labs(t0h + t0l - 1250) <= 600);
        CHECK(labs(t1h + t1l - 1250) <= 600);
    } else {
        near_ns(t0h, 300); near_ns(t1h, 600); near_ns(t0l, 900); near_ns(t1l, 600);
        CHECK(labs(t0h + t0l - 1200) <= 300);
        CHECK(labs(t1h + t1l - 1200) <= 300);
    }
    CHECK(t1h - t0h >= 200);
    long latch_ns = ns_of(t.latch, res_hz);
    CHECK(latch_ns >= (chip == LEDSTRIP_CHIP_WS2812 ? 280000 : 80000));
}

static void test_all_resolutions(void)
{
    static const uint32_t res[] = { 10000000u, 20000000u, 40000000u, 80000000u };
    for (size_t i = 0; i < sizeof(res) / sizeof(res[0]); i++) {
        test_timing_at(LEDSTRIP_CHIP_WS2812, res[i]);
        test_timing_at(LEDSTRIP_CHIP_SK6812, res[i]);
    }
}

static void test_the_resolution_the_hal_uses(void)
{
    test_timing_at(LEDSTRIP_CHIP_WS2812, LEDSTRIP_RMT_RES_HZ);
    test_timing_at(LEDSTRIP_CHIP_SK6812, LEDSTRIP_RMT_RES_HZ);
}

static void test_bad_arguments(void)
{
    ledstrip_timing_t t;
    CHECK_INT(ledstrip_timing(LEDSTRIP_CHIP_WS2812, 1000000u, &t), -EINVAL);
    CHECK_INT(ledstrip_timing(LEDSTRIP_CHIP_WS2812, 160000000u, &t), -EINVAL);
    CHECK_INT(ledstrip_timing((ledstrip_chip_t)7, 20000000u, &t), -EINVAL);
    CHECK_INT(ledstrip_timing(LEDSTRIP_CHIP_WS2812, 20000000u, NULL), -EINVAL);
}

static void test_latch_and_frame_time(void)
{
    CHECK(ledstrip_latch_us(LEDSTRIP_CHIP_WS2812) >= 280);
    CHECK(ledstrip_latch_us(LEDSTRIP_CHIP_SK6812) >= 80);
    /* 8 pixels * 24 bits * 1.25 us = 240 us, plus the 300 us latch. */
    CHECK_INT(ledstrip_frame_us(LEDSTRIP_CHIP_WS2812, 8), 540);
    CHECK(ledstrip_frame_us(LEDSTRIP_CHIP_WS2812, 512) > ledstrip_frame_us(LEDSTRIP_CHIP_WS2812, 511));
}

int main(void)
{
    test_all_resolutions();
    test_the_resolution_the_hal_uses();
    test_bad_arguments();
    test_latch_and_frame_time();
    return t_report("test_ledstrip_timing");
}
