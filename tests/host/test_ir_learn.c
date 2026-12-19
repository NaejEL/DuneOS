/*
 * RADIO-FOLLOWUP-01 (SPEC-ir-03 Q6) — joining the frames of one learned signal,
 * compiled from the shipped sdk/ir/ir_learn.c. Frames are built as the kernel
 * delivers them: mode2 words, one frame per receive timeout.
 */

#include "duneos/ir_learn.h"
#include "duneos/lirc_ioctl.h"
#include "tassert.h"

#include <errno.h>
#include <stdint.h>

#define P(us) (LIRC_MODE2_PULSE | (us))
#define S(us) (LIRC_MODE2_SPACE | (us))

static void test_two_frames_keep_their_gap(void)
{
    uint32_t buf[16];
    ir_learn_raw_t r;
    ir_learn_raw_init(&r, buf, 16);
    const uint32_t a[] = { P(9000), S(4500), P(560) };
    const uint32_t b[] = { P(3000), S(1000), P(500) };
    CHECK_INT(ir_learn_raw_append(&r, a, 3, 0), 0);
    CHECK_INT(ir_learn_raw_append(&r, b, 3, 40000), 0);
    CHECK_INT(r.n, 7);
    const uint32_t want[] = { 9000, 4500, 560, 40000, 3000, 1000, 500 };
    for (int i = 0; i < 7; i++) CHECK_INT(buf[i], want[i]);
}

static void test_three_frames_two_gaps_and_odd_count(void)
{
    uint32_t buf[32];
    ir_learn_raw_t r;
    ir_learn_raw_init(&r, buf, 32);
    const uint32_t f[] = { S(30000), P(100), S(200), P(300), S(32767) };
    CHECK_INT(ir_learn_raw_append(&r, f, 5, 0), 0);
    CHECK_INT(ir_learn_raw_append(&r, f, 5, 40000), 0);
    CHECK_INT(ir_learn_raw_append(&r, f, 5, 41500), 0);
    CHECK_INT(r.n, 11);
    CHECK_INT(r.n % 2, 1);
    CHECK_INT(buf[3], 40000);
    CHECK_INT(buf[7], 41500);
    CHECK_INT(buf[0], 100);
    CHECK_INT(buf[10], 300);
}

static void test_the_bound_refuses_and_leaves_the_record(void)
{
    uint32_t buf[8];
    ir_learn_raw_t r;
    ir_learn_raw_init(&r, buf, 8);
    const uint32_t f[] = { P(1), S(2), P(3), S(4), P(5) };
    CHECK_INT(ir_learn_raw_append(&r, f, 5, 0), 0);
    CHECK_INT(ir_learn_raw_append(&r, f, 5, 9), -ENOSPC);
    CHECK_INT(r.n, 5);
    ir_learn_raw_t big;
    uint32_t w[1024];
    ir_learn_raw_init(&big, w, 1024);
    uint32_t frame[1026];
    for (int i = 0; i < 1026; i++) frame[i] = (i & 1) ? S(100) : P(100);
    CHECK_INT(ir_learn_raw_append(&big, frame, 1026, 0), -ENOSPC);
    CHECK_INT(big.n, 0);
    CHECK_INT(ir_learn_raw_append(&big, frame, 1023, 0), 0);
    CHECK_INT(big.n, 1023);
}

static void test_a_frame_without_a_pulse_is_refused(void)
{
    uint32_t buf[4];
    ir_learn_raw_t r;
    ir_learn_raw_init(&r, buf, 4);
    const uint32_t f[] = { S(100), S(200) };
    CHECK_INT(ir_learn_raw_append(&r, f, 2, 0), -EINVAL);
    CHECK_INT(ir_learn_raw_append(&r, f, 0, 0), -EINVAL);
    CHECK_INT(r.n, 0);
}

static void test_gap_is_timeout_plus_app_measured_delay(void)
{
    CHECK_INT(ir_learn_gap_us(32767, 1000, 1000), 32767);
    CHECK_INT(ir_learn_gap_us(32767, 1000, 8233), 40000);
    CHECK_INT(ir_learn_gap_us(32767, 5000, 1000), 32767);
    CHECK_INT(ir_learn_gap_us(32767, 0, 100000000000ull), LIRC_VALUE_MASK);
}

int main(void)
{
    test_two_frames_keep_their_gap();
    test_three_frames_two_gaps_and_odd_count();
    test_the_bound_refuses_and_leaves_the_record();
    test_a_frame_without_a_pulse_is_refused();
    test_gap_is_timeout_plus_app_measured_delay();
    return t_report("test_ir_learn");
}
