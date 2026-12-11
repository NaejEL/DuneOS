/*
 * ENC-02 — replay A/B pin-level traces through the ENC-01 path: a model of the
 * PCNT unit exactly as arch/xtensa_esp32s3/hal/hal_encoder.c configures it,
 * feeding the SHIPPED enc_decode.c.
 *
 * A trace is the sequence of pin states the PCNT input stage sees after its
 * glitch filter. Each step changes exactly one pin: the edge is counted with
 * the other pin's level at that instant, which is how the hardware counts.
 * Latency is the number of further edges that land between a watch event and
 * the callback reading the count (fast motion, ISR held off).
 *
 * The accumulator is modelled as serviced promptly at each limit (candidate 4
 * of the spec, the IDF accumulation races, is not modelled here).
 */

#include "enc_decode.h"
#include "tassert.h"

#include <stdint.h>
#include <string.h>

#define PIN_A 2u
#define PIN_B 1u

#define TRACE_MAX 2048
#define LOG_MAX   512
#define TURN      24

typedef struct {
    uint8_t s[TRACE_MAX];
    int     n;
} trace_t;

/* CW order of the AB states, A as the high bit: 00 -> 10 -> 11 -> 01. */
static const uint8_t GRAY[4] = { 0u, PIN_A, PIN_A | PIN_B, PIN_B };

static int gray_index(uint8_t s)
{
    for (int i = 0; i < 4; i++)
        if (GRAY[i] == s) return i;
    return -1;
}

static void tr_start(trace_t *t)
{
    t->n    = 1;
    t->s[0] = 0u;
}

static void tr_toggle(trace_t *t, uint8_t pin)
{
    CHECK(t->n < TRACE_MAX);
    if (t->n >= TRACE_MAX) return;
    t->s[t->n] = t->s[t->n - 1] ^ pin;
    t->n++;
}

/* The pin a one-Gray-step move in `dir` changes from the current state. */
static uint8_t step_pin(const trace_t *t, int dir)
{
    int p = gray_index(t->s[t->n - 1]);
    return t->s[t->n - 1] ^ GRAY[(p + dir + 4) % 4];
}

static void tr_step(trace_t *t, int dir)
{
    tr_toggle(t, step_pin(t, dir));
}

static void tr_detents(trace_t *t, int32_t D, int dir, int detents)
{
    for (int i = 0; i < detents * D; i++) tr_step(t, dir);
}

/* Swapping A and B reverses every Gray step: the mirror of a CW motion is CCW. */
static void tr_mirror(const trace_t *in, trace_t *out)
{
    out->n = in->n;
    for (int i = 0; i < in->n; i++) {
        uint8_t s  = in->s[i];
        out->s[i]  = (uint8_t)(((s & PIN_A) ? PIN_B : 0u) | ((s & PIN_B) ? PIN_A : 0u));
    }
}

/* ----- the PCNT model, one row per pcnt_channel_set_*_action call --------- */

typedef enum { EDGE_HOLD, EDGE_INCREASE, EDGE_DECREASE } edge_action_t;
typedef enum { LEVEL_KEEP, LEVEL_INVERSE, LEVEL_HOLD } level_action_t;

typedef struct {
    uint8_t        edge_pin;
    uint8_t        level_pin;
    edge_action_t  pos, neg;
    level_action_t high, low;
} chan_cfg_t;

static const chan_cfg_t CHANNELS[2] = {
    { PIN_A, PIN_B, EDGE_INCREASE, EDGE_DECREASE, LEVEL_INVERSE, LEVEL_KEEP },
    { PIN_B, PIN_A, EDGE_INCREASE, EDGE_DECREASE, LEVEL_KEEP, LEVEL_INVERSE },
};

static int chan_delta(const chan_cfg_t *c, uint8_t before, uint8_t after)
{
    if (((before ^ after) & c->edge_pin) == 0) return 0;

    edge_action_t  e = (after & c->edge_pin) ? c->pos : c->neg;
    level_action_t l = (after & c->level_pin) ? c->high : c->low;
    int d = e == EDGE_INCREASE ? 1 : e == EDGE_DECREASE ? -1 : 0;
    if (l == LEVEL_INVERSE) d = -d;
    if (l == LEVEL_HOLD) d = 0;
    return d;
}

typedef struct {
    int32_t      D;
    int          latency;
    int32_t      hw;
    int32_t      accum;
    int          pending;
    int          age;
    enc_decode_t dec;
    int8_t       log[LOG_MAX];
    int          nlog;
    int          fwd;
    int          back;
} unit_t;

static void unit_isr(unit_t *u)
{
    int32_t det = enc_decode_feed(&u->dec, u->accum + u->hw);
    for (; det != 0; det += det > 0 ? -1 : 1) {
        int8_t sign = det > 0 ? 1 : -1;
        if (sign > 0) u->fwd++; else u->back++;
        CHECK(u->nlog < LOG_MAX);
        if (u->nlog < LOG_MAX) u->log[u->nlog++] = sign;
    }
    u->pending = 0;
}

/* Watch points at 0, +/-D and the +/-2D limits (hal_encoder.c): every multiple
 * of D the hardware counter reaches latches an event. */
static void unit_edge(unit_t *u, int delta)
{
    u->hw += delta;
    int hit = (u->hw % u->D) == 0;
    if (u->hw == 2 * u->D || u->hw == -2 * u->D) {
        u->accum += u->hw;
        u->hw = 0;
    }
    if (hit && !u->pending) {
        u->pending = 1;
        u->age     = 0;
    }
    if (u->pending) {
        if (u->age >= u->latency) unit_isr(u);
        else u->age++;
    }
}

static void replay(const trace_t *t, int32_t D, int latency, unit_t *u)
{
    memset(u, 0, sizeof *u);
    u->D       = D;
    u->latency = latency;
    enc_decode_init(&u->dec, D, 0);

    int32_t lift = 0;
    for (int i = 1; i < t->n; i++) {
        uint8_t before = t->s[i - 1], after = t->s[i];
        CHECK_INT((before ^ after) == PIN_A || (before ^ after) == PIN_B, 1);
        int delta = 0;
        for (int c = 0; c < 2; c++) delta += chan_delta(&CHANNELS[c], before, after);
        int pb = gray_index(before), pa = gray_index(after);
        lift += ((pa - pb + 4) % 4) == 1 ? 1 : -1;
        unit_edge(u, delta);
    }
    if (u->pending) unit_isr(u);
    /* The action table counts the Gray lift of the trace, edge for edge. */
    CHECK_INT(u->accum + u->hw, lift);
}

static const int LATENCIES[] = { 0, 1, 2, 3, 5 };
#define N_LATENCIES (int)(sizeof LATENCIES / sizeof LATENCIES[0])

/* (a) a clean slow turn emits one event per detent, all of its sign. */
static void case_clean_turn(int32_t D)
{
    for (int dir = -1; dir <= 1; dir += 2) {
        trace_t t;
        unit_t  u;
        tr_start(&t);
        tr_detents(&t, D, dir, TURN);
        replay(&t, D, 0, &u);
        CHECK_INT(dir > 0 ? u.fwd : u.back, TURN);
        CHECK_INT(dir > 0 ? u.back : u.fwd, 0);
    }
}

/* (b) the first contact bounces 1, 2, 3 extra times before the second moves —
 * at motion start, and then on every edge of the turn. */
static void case_bounce_start(int32_t D)
{
    for (int dir = -1; dir <= 1; dir += 2)
        for (int extra = 1; extra <= 3; extra++)
            for (int li = 0; li < N_LATENCIES; li++)
                for (int every = 0; every <= 1; every++) {
                    trace_t t;
                    unit_t  u;
                    tr_start(&t);
                    for (int e = 0; e < TURN * D; e++) {
                        uint8_t pin = step_pin(&t, dir);
                        if (e == 0 || every)
                            for (int k = 0; k < extra; k++) {
                                tr_toggle(&t, pin);
                                tr_toggle(&t, pin);
                            }
                        tr_toggle(&t, pin);
                    }
                    replay(&t, D, LATENCIES[li], &u);
                    CHECK_INT(dir > 0 ? u.fwd : u.back, TURN);
                    CHECK_INT(dir > 0 ? u.back : u.fwd, 0);
                }
}

/* (c) fast CCW: minimal edge spacing, so several edges land before the ISR. */
static void case_fast_ccw(int32_t D)
{
    for (int li = 0; li < N_LATENCIES; li++) {
        trace_t t, m;
        unit_t  u;
        tr_start(&t);
        tr_detents(&t, D, -1, TURN);
        replay(&t, D, LATENCIES[li], &u);
        CHECK_INT(u.back, TURN);
        CHECK_INT(u.fwd, 0);

        tr_mirror(&t, &m);
        replay(&m, D, LATENCIES[li], &u);
        CHECK_INT(u.fwd, TURN);
        CHECK_INT(u.back, 0);
    }
}

/* (d) any trace and its mirror emit exact negations, event by event. */
static uint32_t s_rng = 0x9e3779b9u;

static uint32_t rng(void)
{
    s_rng ^= s_rng << 13;
    s_rng ^= s_rng >> 17;
    s_rng ^= s_rng << 5;
    return s_rng;
}

static void case_mirror(int32_t D)
{
    int mismatches = 0, nonempty = 0;

    for (int w = 0; w < 1000; w++) {
        trace_t t, m;
        unit_t  u, um;
        int     len     = 1 + (int)(rng() % 400);
        int     latency = (int)(rng() % 6);

        tr_start(&t);
        for (int i = 0; i < len; i++) {
            /* Mostly forward with reversals and bounce, like a hand on a knob. */
            uint32_t r = rng() % 8;
            if (r < 5)       tr_step(&t, +1);
            else if (r < 7)  tr_step(&t, -1);
            else             tr_toggle(&t, (rng() & 1) ? PIN_A : PIN_B);
        }
        tr_mirror(&t, &m);
        replay(&t, D, latency, &u);
        replay(&m, D, latency, &um);

        if (u.nlog != um.nlog) mismatches++;
        else
            for (int i = 0; i < u.nlog; i++)
                if (u.log[i] != -um.log[i]) { mismatches++; break; }
        if (u.nlog > 0) nonempty++;
    }
    CHECK_INT(mismatches, 0);
    CHECK(nonempty > 500);
}

/*
 * (e) a finger backing off one detent mid-turn is one opposite event, kept.
 * A hand rests on the detent before reversing, for far longer than any ISR
 * latency, so the callback has read the count there: latency 0. A reversal
 * inside the latency window (second loop) is merged with the step it undoes —
 * both vanish, the net is kept, nothing is invented.
 */
static void case_genuine_reversal(int32_t D)
{
    for (int dir = -1; dir <= 1; dir += 2) {
        trace_t t;
        unit_t  u;
        tr_start(&t);
        tr_detents(&t, D, dir, 5);
        tr_detents(&t, D, -dir, 1);
        tr_detents(&t, D, dir, 5);

        replay(&t, D, 0, &u);
        CHECK_INT(u.nlog, 11);
        for (int i = 0; i < u.nlog && i < 11; i++)
            CHECK_INT(u.log[i], i == 5 ? -dir : dir);

        for (int li = 0; li < N_LATENCIES; li++) {
            replay(&t, D, LATENCIES[li], &u);
            CHECK_INT(u.fwd - u.back, dir * 9);
            CHECK(u.nlog == 11 || u.nlog == 9);
        }
    }
}

/*
 * AC3 — candidate 3: the level pin bounces across the other pin's edge. CW from
 * a rest, A has risen (00 -> 10); B rises while A is momentarily low, so the
 * pins read 10 -> 00 -> 01 -> 11 instead of 10 -> 11. Physically the knob makes
 * one clean CW turn.
 */
static void build_slip_turn(trace_t *t, int32_t D)
{
    tr_start(t);
    tr_toggle(t, PIN_A);
    tr_toggle(t, PIN_A);
    tr_toggle(t, PIN_B);
    tr_toggle(t, PIN_A);
    /* A sits on its physical position 2 again: the rest of the turn is clean. */
    for (int i = 0; i < TURN * D - 2; i++) tr_step(t, +1);
}

static void case_level_bounce(int32_t D)
{
    for (int li = 0; li < N_LATENCIES; li++) {
        trace_t t, genuine;
        unit_t  u, ug;

        build_slip_turn(&t, D);
        replay(&t, D, LATENCIES[li], &u);

        /* The ENC-01 path loses detents on it: the counter ends 4 counts (one
         * Gray cycle) short, which no decode can recover. At D = 2 that is two
         * detents, and when the callback reads the count at the bottom of the
         * slip one of them comes out reversed: 23 forward + 1 back over a
         * 24-detent turn, the shape of H1 slow CW and of H4 run 2's mid-leg
         * reversal. Under latency the slip and its recovery can merge. */
        CHECK_INT(u.fwd - u.back, TURN - 4 / D);
        if (LATENCIES[li] == 0) {
            CHECK_INT(u.fwd, TURN - 1);
            CHECK_INT(u.back, D == 2 ? 1 : 0);
        }
        CHECK_INT(u.accum + u.hw, TURN * D - 4);

        /* Why it is not a firmware cause: the same pins come from a genuine
         * motion — half a step forward, back 1.5 detent-steps, then on — so a
         * decode that emitted anything else here would misreport that motion,
         * the very reversal case (e) requires kept. */
        tr_start(&genuine);
        tr_step(&genuine, +1);
        tr_step(&genuine, -1);
        tr_step(&genuine, -1);
        tr_step(&genuine, -1);
        while (genuine.n < t.n) tr_step(&genuine, +1);
        CHECK_INT(genuine.n, t.n);
        CHECK_INT(memcmp(genuine.s, t.s, (size_t)t.n), 0);
        replay(&genuine, D, LATENCIES[li], &ug);
        CHECK_INT(ug.fwd, u.fwd);
        CHECK_INT(ug.back, u.back);
    }
}

int main(void)
{
    static const int32_t sizes[] = { 2, 4 };

    for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        int32_t D = sizes[i];
        case_clean_turn(D);
        case_bounce_start(D);
        case_fast_ccw(D);
        case_mirror(D);
        case_genuine_reversal(D);
        case_level_bounce(D);
    }
    return t_report("test_enc_replay");
}
