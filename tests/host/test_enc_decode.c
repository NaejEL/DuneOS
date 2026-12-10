/*
 * ENC-01 — the count -> detent decode shared by both encoder HAL backends.
 *
 * A "sample" is the count the decoder sees when an interrupt (PCNT) or a poll
 * (fallback) runs; fast motion moves the count several steps between samples,
 * which is why most cases feed bursts rather than single counts.
 */

#include "enc_decode.h"
#include "tassert.h"

#include <stdint.h>
#include <stdlib.h>

typedef struct {
    int fwd;
    int back;
} emitted_t;

static void tally(emitted_t *e, int32_t n)
{
    if (n > 0) e->fwd  += n;
    if (n < 0) e->back -= n;
}

static emitted_t run_unit(int32_t per_detent, const int32_t *pos, size_t n)
{
    enc_decode_t d;
    emitted_t    e = { 0, 0 };

    enc_decode_init(&d, per_detent, pos[0]);
    for (size_t i = 1; i < n; i++) tally(&e, enc_decode_feed(&d, pos[i]));
    return e;
}

/*
 * The pre-ENC-01 PCNT backend (827530d hal_encoder.c), as a model: a watch point
 * at +/-D latches when the hardware count reaches it, the callback emits the
 * watch point's sign, and pcnt_unit_clear_count() zeroes the hardware counter at
 * whatever value it holds when the ISR actually runs — the next sample.
 */
static emitted_t run_clear_on_reach(int32_t per_detent, const int32_t *pos, size_t n)
{
    emitted_t e       = { 0, 0 };
    int32_t   offset  = pos[0];
    int       pending = 0;

    for (size_t i = 1; i < n; i++) {
        if (pending) {
            offset  = pos[i];
            pending = 0;
        }
        int32_t hw = pos[i] - offset;
        if (hw >= per_detent)       { e.fwd++;  pending = 1; }
        else if (hw <= -per_detent) { e.back++; pending = 1; }
    }
    return e;
}

static void feed_expect(enc_decode_t *d, int32_t count, int32_t want)
{
    CHECK_INT(enc_decode_feed(d, count), want);
}

/* (a) monotone motion, one count at a time and in bursts, remainder carried. */
static void case_monotone(int32_t D, int32_t sign)
{
    enc_decode_t d;
    int32_t      total = 0;
    int32_t      c     = 0;

    enc_decode_init(&d, D, 0);
    for (int32_t k = 1; k <= 4 * D + 1; k++) total += enc_decode_feed(&d, sign * k);
    CHECK_INT(total, sign * 4);
    CHECK_INT(d.ref, sign * 4 * D);

    enc_decode_init(&d, D, 0);
    total = 0;
    c += 3;  total += enc_decode_feed(&d, sign * c);
    c += 1;  total += enc_decode_feed(&d, sign * c);
    CHECK_INT(total, sign * (4 / D));
    CHECK_INT(c - sign * d.ref, 4 % D);

    enc_decode_init(&d, D, 0);
    feed_expect(&d, sign * 9, sign * (9 / D));
    CHECK_INT(sign * (sign * 9 - d.ref), 9 % D);
    /* The carried remainder (1) completes the next detent with D - 1 more. */
    feed_expect(&d, sign * (9 + D - 2), 0);
    feed_expect(&d, sign * (9 + D - 1), sign);
}

/* (b) bounce of up to D - 1 counts around a rest emits nothing. */
static void case_bounce(int32_t D)
{
    enc_decode_t d;

    for (int32_t rest = -3 * D; rest <= 3 * D; rest += D) {
        enc_decode_init(&d, D, rest);
        for (int i = 0; i < 50; i++) {
            feed_expect(&d, rest + (D - 1), 0);
            feed_expect(&d, rest - (D - 1), 0);
            feed_expect(&d, rest, 0);
        }
        CHECK_INT(d.ref, rest);
    }
}

/*
 * (c) flick and settle. Positions are in half-detents (D / 2 counts), which is
 * the literal 0,1,2,3,2,1,2 at D = 2: reach the detent, overshoot it by half a
 * detent before the ISR runs, spring back half a detent past the rest, settle.
 */
static void flick_positions(int32_t D, int32_t sign, int32_t out[7])
{
    static const int32_t half[7] = { 0, 1, 2, 3, 2, 1, 2 };
    for (int i = 0; i < 7; i++) out[i] = sign * half[i] * (D / 2);
}

static void case_flick(int32_t D)
{
    int32_t pos[7];

    flick_positions(D, +1, pos);
    emitted_t u = run_unit(D, pos, 7);
    CHECK_INT(u.fwd, 1);
    CHECK_INT(u.back, 0);

    flick_positions(D, -1, pos);
    u = run_unit(D, pos, 7);
    CHECK_INT(u.fwd, 0);
    CHECK_INT(u.back, 1);
}

/*
 * AC3 — the same flick against the pre-fix rule. It must produce the reverse
 * step the PO saw on hardware; if this model ever stops failing, case (c) no
 * longer proves anything about the fix.
 */
static void case_flick_bites(int32_t D)
{
    int32_t pos[7];

    flick_positions(D, +1, pos);
    emitted_t old = run_clear_on_reach(D, pos, 7);
    CHECK_INT(old.fwd, 1);
    CHECK(old.back >= 1);

    flick_positions(D, -1, pos);
    old = run_clear_on_reach(D, pos, 7);
    CHECK_INT(old.back, 1);
    CHECK(old.fwd >= 1);
}

/* (d) one jump accumulated across a hardware limit. */
static void case_jump(int32_t D)
{
    enc_decode_t d;

    for (int32_t sign = -1; sign <= 1; sign += 2) {
        enc_decode_init(&d, D, 0);
        feed_expect(&d, sign * (4 * D + 1), sign * 4);
        CHECK_INT(sign * (4 * D + 1) - d.ref, sign);

        enc_decode_init(&d, D, 0);
        feed_expect(&d, sign * 9, sign * (9 / D));
        CHECK_INT(sign * 9 - d.ref, sign * (9 % D));
    }
}

/* (e) random walks that return to their start emit net zero, at any sampling. */
static uint32_t s_rng = 0x2545f491u;

static uint32_t rng(void)
{
    s_rng ^= s_rng << 13;
    s_rng ^= s_rng >> 17;
    s_rng ^= s_rng << 5;
    return s_rng;
}

static void case_random_walks(int32_t D)
{
    int nonzero = 0;

    for (int w = 0; w < 1000; w++) {
        int32_t      start = (int32_t)(rng() % 64) * D - 32 * D;
        int          half  = 1 + (int)(rng() % 60);
        int32_t      steps[240];
        int          n     = 0;
        enc_decode_t every, sparse;
        int32_t      net_every = 0, net_sparse = 0;
        int32_t      c = start;

        for (int i = 0; i < half; i++) steps[n++] = (rng() & 1) ? 1 : -1;
        for (int i = 0; i < half; i++) steps[n++] = -steps[i];
        for (int i = n - 1; i > 0; i--) {
            int j = (int)(rng() % (uint32_t)(i + 1));
            int32_t t = steps[i]; steps[i] = steps[j]; steps[j] = t;
        }

        enc_decode_init(&every, D, start);
        enc_decode_init(&sparse, D, start);
        for (int i = 0; i < n; i++) {
            c += steps[i];
            net_every += enc_decode_feed(&every, c);
            if (rng() % 3 == 0 || i == n - 1) net_sparse += enc_decode_feed(&sparse, c);
        }
        CHECK_INT(c, start);
        if (net_every != 0 || net_sparse != 0) nonzero++;
    }
    CHECK_INT(nonzero, 0);
}

/* The accumulator is free-running: crossing INT32_MAX must not break decode. */
static void case_wrap(int32_t D)
{
    enc_decode_t d;
    int32_t      start = INT32_MAX - D;

    enc_decode_init(&d, D, start);
    feed_expect(&d, (int32_t)((uint32_t)start + (uint32_t)(2 * D)), 2);
    feed_expect(&d, start, -2);
}

int main(void)
{
    static const int32_t sizes[] = { 2, 4 };

    for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        int32_t D = sizes[i];
        case_monotone(D, +1);
        case_monotone(D, -1);
        case_bounce(D);
        case_flick(D);
        case_flick_bites(D);
        case_jump(D);
        case_random_walks(D);
        case_wrap(D);
    }
    return t_report("test_enc_decode");
}
