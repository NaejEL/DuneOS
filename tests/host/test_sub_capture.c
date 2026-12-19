/*
 * test_sub_capture — the shipped sdk/radio/sub_capture.c: LIRC mode2 words to
 * Flipper RAW samples, the worst case through sub_serialize()/sub_parse(), and
 * the capture file name picker.
 */

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "duneos/lirc_ioctl.h"
#include "duneos/sub_capture.h"
#include "duneos/sub_file.h"
#include "tassert.h"

#define P(us) (LIRC_MODE2_PULSE | (us))
#define S(us) (LIRC_MODE2_SPACE | (us))

static void test_signs_and_values(void)
{
    int32_t out[8];
    sub_cap_t c;
    sub_cap_init(&c, out, 8);
    const uint32_t w[] = { P(300), S(700), P(100) };
    CHECK_INT(sub_cap_feed(&c, w, 3), SUB_CAP_MORE);
    CHECK_INT(sub_cap_finish(&c), 3);
    CHECK_INT(out[0], 300);
    CHECK_INT(out[1], -700);
    CHECK_INT(out[2], 100);
}

static void test_same_sign_runs_merge(void)
{
    int32_t out[8];
    sub_cap_t c;
    sub_cap_init(&c, out, 8);
    const uint32_t w[] = { P(300), P(200), S(100), S(50), S(25), P(10) };
    sub_cap_feed(&c, w, 6);
    CHECK_INT(sub_cap_finish(&c), 3);
    CHECK_INT(out[0], 500);
    CHECK_INT(out[1], -175);
    CHECK_INT(out[2], 10);
}

static void test_leading_space_is_dropped(void)
{
    int32_t out[8];
    sub_cap_t c;
    sub_cap_init(&c, out, 8);
    const uint32_t w[] = { S(900), LIRC_MODE2_TIMEOUT | 5000, P(300), S(700) };
    sub_cap_feed(&c, w, 4);
    CHECK_INT(sub_cap_finish(&c), 2);
    CHECK_INT(out[0], 300);
    CHECK_INT(out[1], -700);
}

static void test_timeout_is_one_space(void)
{
    int32_t out[8];
    sub_cap_t c;
    sub_cap_init(&c, out, 8);
    const uint32_t w[] = { P(300), LIRC_MODE2_TIMEOUT | 32767, P(250) };
    sub_cap_feed(&c, w, 3);
    CHECK_INT(sub_cap_finish(&c), 3);
    CHECK_INT(out[1], -32767);

    sub_cap_init(&c, out, 8);
    const uint32_t m[] = { P(300), S(100), LIRC_MODE2_TIMEOUT | 32767 };
    sub_cap_feed(&c, m, 3);
    CHECK_INT(sub_cap_finish(&c), 2);
    CHECK_INT(out[1], -32867);
}

/* SUBGHZ-04: an overflow is a gap, not the end. */
static void test_overflow_marks_a_gap_and_the_capture_goes_on(void)
{
    int32_t out[8];
    sub_cap_t c;
    sub_cap_init(&c, out, 8);
    const uint32_t w[] = { P(300), S(700), P(200), LIRC_MODE2_OVERFLOW, P(999), S(111) };
    CHECK_INT(sub_cap_feed(&c, w, 6), SUB_CAP_MORE);
    CHECK_INT(sub_cap_finish(&c), 6);
    CHECK_INT(c.overflows, 1);
    CHECK_INT(c.status, SUB_CAP_MORE);
    CHECK_INT(out[0], 300);
    CHECK_INT(out[1], -700);
    CHECK_INT(out[2], 200);
    CHECK_INT(out[3], -SUB_CAPTURE_MAX_US);
    CHECK_INT(out[4], 999);
    CHECK_INT(out[5], -111);

    /* A gap inside a space extends it; a gap before anything is recorded is
     * only counted. */
    sub_cap_init(&c, out, 8);
    const uint32_t m[] = { LIRC_MODE2_OVERFLOW, P(300), S(100), LIRC_MODE2_OVERFLOW, S(50), P(10) };
    sub_cap_feed(&c, m, 6);
    CHECK_INT(sub_cap_finish(&c), 3);
    CHECK_INT(c.overflows, 2);
    CHECK_INT(out[0], 300);
    CHECK_INT(out[1], -SUB_CAPTURE_MAX_US);
    CHECK_INT(out[2], 10);
}

static void test_magnitude_is_clamped(void)
{
    int32_t out[4];
    sub_cap_t c;
    sub_cap_init(&c, out, 4);
    const uint32_t w[] = { P(LIRC_VALUE_MASK), P(LIRC_VALUE_MASK), S(LIRC_VALUE_MASK) };
    sub_cap_feed(&c, w, 3);
    CHECK_INT(sub_cap_finish(&c), 2);
    CHECK_INT(out[0], SUB_CAPTURE_MAX_US);
    CHECK_INT(out[1], -SUB_CAPTURE_MAX_US);
}

static void test_stops_at_the_replay_bound(void)
{
    static int32_t out[SUB_CAPTURE_MAX_SAMPLES + 8];
    static uint32_t w[SUB_CAPTURE_MAX_SAMPLES * 2];
    for (size_t i = 0; i < SUB_CAPTURE_MAX_SAMPLES * 2; i++)
        w[i] = (i % 2 == 0) ? P(100) : S(100);
    memset(out, 0x5A, sizeof(out));

    sub_cap_t c;
    sub_cap_init(&c, out, SUB_CAPTURE_MAX_SAMPLES + 8);
    CHECK_INT(c.cap, SUB_CAPTURE_MAX_SAMPLES);
    CHECK_INT(sub_cap_feed(&c, w, SUB_CAPTURE_MAX_SAMPLES * 2), SUB_CAP_FULL);
    CHECK_INT(sub_cap_finish(&c), SUB_CAPTURE_MAX_SAMPLES);
    for (size_t i = SUB_CAPTURE_MAX_SAMPLES; i < SUB_CAPTURE_MAX_SAMPLES + 8; i++)
        CHECK_INT(out[i], 0x5A5A5A5A);

    sub_cap_init(&c, out, SUB_CAPTURE_MAX_SAMPLES);
    CHECK_INT(sub_cap_feed(&c, w, SUB_CAPTURE_MAX_SAMPLES), SUB_CAP_MORE);
    CHECK_INT(sub_cap_finish(&c), SUB_CAPTURE_MAX_SAMPLES);
    CHECK_INT(c.status, SUB_CAP_MORE);
}

static void test_never_writes_past_a_small_array(void)
{
    int32_t out[4 + 2];
    memset(out, 0x5A, sizeof(out));
    uint32_t w[16];
    for (size_t i = 0; i < 16; i++) w[i] = (i % 2 == 0) ? P(10) : S(10);
    sub_cap_t c;
    sub_cap_init(&c, out, 4);
    CHECK_INT(sub_cap_feed(&c, w, 16), SUB_CAP_FULL);
    CHECK_INT(sub_cap_finish(&c), 4);
    CHECK_INT(out[4], 0x5A5A5A5A);
    CHECK_INT(out[5], 0x5A5A5A5A);
}

/* SUBGHZ-04 AC13: the 16384-sample buffer is accepted whole, and its end is
 * reported as full. */
static void test_a_16384_sample_buffer_fills_and_reports_full(void)
{
    static int32_t out[16384];
    static uint32_t w[16384 + 64];
    for (size_t i = 0; i < sizeof(w) / sizeof(w[0]); i++)
        w[i] = (i % 2 == 0) ? P(100 + (uint32_t)(i % 7)) : S(100 + (uint32_t)(i % 5));
    sub_cap_t c;
    sub_cap_init(&c, out, 16384);
    CHECK_INT(c.cap, 16384);
    CHECK_INT(sub_cap_feed(&c, w, 16384 + 64), SUB_CAP_FULL);
    CHECK_INT(sub_cap_finish(&c), 16384);
    CHECK_INT(c.overflows, 0);
    CHECK_INT(c.status, SUB_CAP_FULL);
    CHECK_INT(out[0], 100);
}

typedef struct {
    size_t        total;
    size_t        biggest;
    sub_parser_t *parser;
} count_sink_t;

static int count_sink(void *ctx, const char *buf, size_t len)
{
    count_sink_t *s = ctx;
    s->total += len;
    if (len > s->biggest) s->biggest = len;
    sub_parser_feed(s->parser, buf, len);
    return 0;
}

/* The worst case: every sample at the clamp. The writer streams it in small
 * pieces and the parser reads it back, with no whole-file buffer anywhere. */
static void test_worst_case_streams_without_a_whole_file_buffer(void)
{
    static int32_t out[SUB_CAPTURE_MAX_SAMPLES];
    static int32_t back[SUB_CAPTURE_MAX_SAMPLES];
    static uint32_t w[SUB_CAPTURE_MAX_SAMPLES + 1];
    for (size_t i = 0; i < SUB_CAPTURE_MAX_SAMPLES + 1; i++)
        w[i] = (i % 2 == 0) ? P(LIRC_VALUE_MASK) : S(LIRC_VALUE_MASK);

    sub_cap_t c;
    sub_cap_init(&c, out, SUB_CAPTURE_MAX_SAMPLES);
    sub_cap_feed(&c, w, SUB_CAPTURE_MAX_SAMPLES);
    size_t n = sub_cap_finish(&c);
    CHECK_INT(n, SUB_CAPTURE_MAX_SAMPLES);

    sub_meta_t m;
    memset(&m, 0, sizeof(m));
    m.frequency_hz = 915000000u;
    m.preset       = SUB_PRESET_2FSK_476;
    m.is_raw       = true;

    sub_meta_t pm;
    sub_parser_t p;
    sub_parser_init(&p, &pm, back, SUB_CAPTURE_MAX_SAMPLES);
    count_sink_t cs = { 0, 0, &p };
    CHECK_INT(sub_serialize_to(&m, out, n, count_sink, &cs), 0);
    size_t pn = 0;
    CHECK_INT(sub_parser_finish(&p, &pn), 0);
    CHECK(cs.biggest <= 256);
    CHECK(cs.total > 100 * 1024);
    CHECK(pm.is_raw);
    CHECK(pm.replayable);
    CHECK_INT(pn, n);
    CHECK_INT(memcmp(out, back, n * sizeof(out[0])), 0);
}

/* SUBGHZ-04 AC12: the RSSI gate. One word per millisecond, alternating, the
 * stream starting on a space; readings every 2 ms: below until 10 ms, above at
 * 10, 12 and 14 ms, below after. */
static size_t run_gate(sub_gate_t *g, int below_dbm, int above_dbm, uint32_t *out)
{
    size_t o = 0;
    for (int i = 0; i < 30; i++) {
        uint64_t t = (uint64_t)i * 1000;
        if (t % 2000 == 0) sub_gate_poll(g, (t >= 10000 && t <= 14000) ? above_dbm : below_dbm);
        uint32_t w = (i % 2 == 0) ? S(1000) : P(1000);
        o += sub_gate_filter(g, &w, 1, out + o, 64 - o);
    }
    return o;
}

static void test_rssi_gate_keeps_only_the_burst_and_its_hold(void)
{
    sub_gate_t g;
    uint32_t out[64];
    sub_gate_init(&g, -70, 3000, 0);
    size_t n = run_gate(&g, -95, -50, out);

    /* Open from 10 ms to 14 ms + 3 ms hold = [10, 17): words 10..16; the
     * space at 10 ms is the leading one and is dropped. */
    CHECK_INT(n, 6);
    CHECK(LIRC_IS_PULSE(out[0]));
    for (size_t i = 0; i < n; i++) CHECK_INT(LIRC_VALUE(out[i]), 1000);

    int32_t samples[16];
    sub_cap_t c;
    sub_cap_init(&c, samples, 16);
    sub_cap_feed(&c, out, n);
    CHECK_INT(sub_cap_finish(&c), 6);
    CHECK(samples[0] > 0);
    CHECK_INT(samples[5], -1000);
}

static void test_rssi_gate_drops_everything_below_the_threshold(void)
{
    sub_gate_t g;
    uint32_t out[64];
    sub_gate_init(&g, -70, 3000, 0);
    CHECK_INT(run_gate(&g, -95, -71, out), 0);
}

static void test_rssi_gate_joins_two_bursts_with_one_long_space(void)
{
    sub_gate_t g;
    uint32_t out[64];
    sub_gate_init(&g, -70, 1500, 0);
    size_t o = 0;
    for (int i = 0; i < 40; i++) {
        uint64_t t = (uint64_t)i * 1000;
        bool on = (t >= 4000 && t < 8000) || (t >= 24000 && t < 28000);
        if (t % 1000 == 0) sub_gate_poll(&g, on ? -40 : -100);
        uint32_t w = (i % 2 == 0) ? P(1000) : S(1000);
        o += sub_gate_filter(&g, &w, 1, out + o, 64 - o);
    }
    int gaps = 0;
    for (size_t i = 0; i < o; i++)
        if (LIRC_IS_SPACE(out[i]) && LIRC_VALUE(out[i]) == (uint32_t)SUB_CAPTURE_MAX_US) gaps++;
    CHECK_INT(gaps, 1);
    CHECK(LIRC_IS_PULSE(out[0]));
}

static void test_rssi_gate_pre_roll_keeps_the_start_of_the_burst(void)
{
    sub_gate_t g;
    uint32_t out[64];
    sub_gate_init(&g, -70, 2000, 3000);
    size_t o = 0;
    /* The poll that sees the carrier comes at 10 ms, the burst began at 7 ms. */
    for (int i = 0; i < 20; i++) {
        uint64_t t = (uint64_t)i * 1000;
        if (t == 10000) sub_gate_poll(&g, -40);
        uint32_t w = (i % 2 == 1) ? P(1000) : S(1000);
        o += sub_gate_filter(&g, &w, 1, out + o, 64 - o);
    }
    CHECK(LIRC_IS_PULSE(out[0]));
    CHECK_INT(o, 5);
    CHECK_INT(g.clock_us, 20000);

    /* Without the pre-roll the same stream loses those 3 ms. */
    sub_gate_init(&g, -70, 2000, 0);
    o = 0;
    for (int i = 0; i < 20; i++) {
        if (i == 10) sub_gate_poll(&g, -40);
        uint32_t w = (i % 2 == 1) ? P(1000) : S(1000);
        o += sub_gate_filter(&g, &w, 1, out + o, 64 - o);
    }
    CHECK_INT(o, 1);
}

static const char *const TAKEN_BY_TEST[] = { "raw_000.sub", "raw_002.sub" };

static int taken_listed(void *ctx, const char *name)
{
    (void)ctx;
    for (size_t i = 0; i < sizeof(TAKEN_BY_TEST) / sizeof(TAKEN_BY_TEST[0]); i++)
        if (strcmp(name, TAKEN_BY_TEST[i]) == 0) return 1;
    return 0;
}

static int taken_all(void *ctx, const char *name)
{
    (void)name;
    (*(int *)ctx)++;
    return 1;
}

static void test_name_picker(void)
{
    char name[SUB_CAPTURE_NAME_MAX];
    CHECK_INT(sub_capture_pick_name(taken_listed, NULL, name, sizeof(name)), 0);
    CHECK_STR(name, "raw_001.sub");

    int asked = 0;
    CHECK_INT(sub_capture_pick_name(taken_all, &asked, name, sizeof(name)), -ENOSPC);
    CHECK_INT(asked, SUB_CAPTURE_NAME_COUNT);

    CHECK_INT(sub_capture_pick_name(taken_listed, NULL, name, 4), -EINVAL);
    CHECK_INT(sub_capture_pick_name(NULL, NULL, name, sizeof(name)), -EINVAL);
}

int main(void)
{
    test_signs_and_values();
    test_same_sign_runs_merge();
    test_leading_space_is_dropped();
    test_timeout_is_one_space();
    test_overflow_marks_a_gap_and_the_capture_goes_on();
    test_magnitude_is_clamped();
    test_stops_at_the_replay_bound();
    test_never_writes_past_a_small_array();
    test_a_16384_sample_buffer_fills_and_reports_full();
    test_worst_case_streams_without_a_whole_file_buffer();
    test_rssi_gate_keeps_only_the_burst_and_its_hold();
    test_rssi_gate_drops_everything_below_the_threshold();
    test_rssi_gate_joins_two_bursts_with_one_long_space();
    test_rssi_gate_pre_roll_keeps_the_start_of_the_burst();
    test_name_picker();
    return t_report("test_sub_capture");
}
