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

/* The text buffer of subghz_replay. */
#define APP_TEXT_MAX 8192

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

static void test_overflow_ends_the_capture(void)
{
    int32_t out[8];
    sub_cap_t c;
    sub_cap_init(&c, out, 8);
    const uint32_t w[] = { P(300), S(700), LIRC_MODE2_OVERFLOW, P(999) };
    CHECK_INT(sub_cap_feed(&c, w, 4), SUB_CAP_OVERFLOW);
    CHECK_INT(sub_cap_finish(&c), 2);
    CHECK_INT(c.status, SUB_CAP_OVERFLOW);
    CHECK_INT(out[1], -700);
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

static void test_worst_case_fits_the_app_text_buffer(void)
{
    static int32_t out[SUB_CAPTURE_MAX_SAMPLES];
    static int32_t back[SUB_CAPTURE_MAX_SAMPLES];
    static uint32_t w[SUB_CAPTURE_MAX_SAMPLES + 1];
    static char text[APP_TEXT_MAX];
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
    size_t len = 0;
    CHECK_INT(sub_serialize(&m, out, n, text, sizeof(text), &len), 0);
    CHECK(len < sizeof(text));

    sub_meta_t pm;
    size_t pn = 0;
    CHECK_INT(sub_parse(text, len, &pm, back, SUB_CAPTURE_MAX_SAMPLES, &pn), 0);
    CHECK(pm.is_raw);
    CHECK(pm.replayable);
    CHECK_INT(pn, n);
    CHECK_INT(memcmp(out, back, n * sizeof(out[0])), 0);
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
    test_overflow_ends_the_capture();
    test_magnitude_is_clamped();
    test_stops_at_the_replay_bound();
    test_never_writes_past_a_small_array();
    test_worst_case_fits_the_app_text_buffer();
    test_name_picker();
    return t_report("test_sub_capture");
}
