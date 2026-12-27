/*
 * The counting engine of hal_encoder.c (ll_pcnt_enc.h), the shipped text, with the decoder it feeds,
 * against a register-level model of the pulse counter (fake_pcnt/hal/pcnt_ll.h).
 */
#include <stdio.h>
#include <stdlib.h>

#include "enc_decode.h"
#include "ll_pcnt_enc.h"
#include "tassert.h"

static pcnt_dev_t   hw;
static ll_enc_t     enc;
static enc_decode_t dec;
static int32_t      detents, interrupts;
static bool         held;      /* the handler cannot run: a flash write */
static unsigned     gray;

static void handler(void)
{
    int32_t position = 0;
    if (held || !(hw.int_raw & hw.int_ena)) return;
    interrupts++;
    CHECK(ll_enc_isr(&hw, &enc, &position));
    detents += enc_decode_feed(&dec, position);
}

static void turn(int counts)
{
    static const uint8_t a[] = { 0, 1, 1, 0 };
    int step = counts < 0 ? 3 : 1;
    for (int n = abs(counts); n > 0; n--) {
        unsigned next = (gray + (unsigned)step) & 3u;
        fake_edge(&hw, a[next] != a[gray] ? 0 : 1);
        gray = next;
        handler();
    }
}

static void fresh(int detent)
{
    memset(&hw, 0, sizeof hw);
    gray = 0;
    held = false;
    ll_enc_setup(&hw, detent, 0);
    ll_enc_start(&hw, &enc);
    enc_decode_init(&dec, detent, 0);
    handler();
    detents = interrupts = 0;
}

static void test_every_detent_is_reported_when_it_is_reached(void)
{
    for (int d = 1; d <= 4; d++) {
        fresh(d);
        for (int i = 1; i <= 100; i++) {
            turn(d - 1);
            CHECK_INT(detents, i - 1);
            turn(1);
            CHECK_INT(detents, i);
        }
        for (int i = 99; i >= -100; i--) {
            turn(-d);
            CHECK_INT(detents, i);
        }
        CHECK(interrupts <= 300 + 4);
    }
}

static void test_a_bounce_inside_a_detent_reports_nothing(void)
{
    fresh(4);
    turn(8);
    for (int i = 0; i < 50; i++) {
        turn(3); turn(-3); turn(-3); turn(3);
    }
    CHECK_INT(detents, 2);
}

static void test_a_handler_held_off_loses_nothing(void)
{
    static const int turns[] = { 1, 2, 3, 5, 50, 4000, -1, -7, -4000 };
    for (int d = 2; d <= 4; d += 2) {
        for (unsigned i = 0; i < sizeof turns / sizeof turns[0]; i++) {
            fresh(d);
            turn(3 * d);
            held = true;
            turn(turns[i] * d);
            held = false;
            handler();
            CHECK_INT(detents, 3 + turns[i]);
            turn(d);
            CHECK_INT(detents, 4 + turns[i]);
        }
    }
}

/* The position unit goes round its 16-bit range both ways, and turns back on the seam. */
static void test_the_range_end_is_no_event(void)
{
    fresh(4);
    turn(4 * 20000);
    CHECK_INT(detents, 20000);
    turn(-4 * 41000);
    CHECK_INT(detents, -21000);
    fresh(4);
    turn(LL_ENC_POSITION_SPAN - 1);
    int32_t at = detents;
    for (int i = 0; i < 20; i++) { turn(1); turn(-1); }
    CHECK_INT(detents, at);
    CHECK_INT(ll_enc_position(&hw, &enc), LL_ENC_POSITION_SPAN - 1);
}

static void test_an_interrupt_of_another_owner_is_left_alone(void)
{
    int32_t position = 77;
    fresh(2);
    hw.int_ena |= 1u << 3;
    hw.int_raw |= 1u << 3;
    CHECK(!ll_enc_isr(&hw, &enc, &position));
    CHECK_INT(position, 77);
    CHECK_INT(hw.int_raw & (1u << 3), 1u << 3);
}

static void test_stopped_it_counts_nothing_and_starts_from_zero(void)
{
    fresh(2);
    turn(3);
    ll_enc_stop(&hw);
    CHECK_INT(hw.int_ena & 1u, 0);
    turn(10);
    CHECK_INT(detents, 1);
    ll_enc_start(&hw, &enc);
    enc_decode_init(&dec, 2, 0);
    detents = 0;
    CHECK_INT(ll_enc_position(&hw, &enc), 0);
    turn(4);
    CHECK_INT(detents, 2);
}

static void test_the_filter_is_the_same_on_both_units_or_on_none(void)
{
    ll_enc_setup(&hw, 2, 400);
    CHECK(hw.u[0].filter && hw.u[1].filter);
    CHECK_INT(hw.u[0].filter_thres, 400);
    CHECK_INT(hw.u[1].filter_thres, 400);
    ll_enc_setup(&hw, 2, PCNT_LL_MAX_GLITCH_WIDTH + 1);
    CHECK(!hw.u[0].filter && !hw.u[1].filter);
}

int main(void)
{
    test_every_detent_is_reported_when_it_is_reached();
    test_a_bounce_inside_a_detent_reports_nothing();
    test_a_handler_held_off_loses_nothing();
    test_the_range_end_is_no_event();
    test_an_interrupt_of_another_owner_is_left_alone();
    test_stopped_it_counts_nothing_and_starts_from_zero();
    test_the_filter_is_the_same_on_both_units_or_on_none();
    return t_report("test_hal_ll_pcnt");
}
