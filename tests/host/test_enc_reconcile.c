/*
 * INPUT-ISR-01: re-seating the encoder decoder after the counter was parked,
 * from the SHIPPED enc_reconcile.c feeding the SHIPPED enc_decode.c.
 *
 * The counter is modelled as the PCNT unit hal_encoder.c configures: every A/B
 * transition adds one count, +1 for the CW step of 00 -> 10 -> 11 -> 01, -1 for
 * the other way. A detent is `per_detent` transitions.
 */

#include "enc_decode.h"
#include "enc_reconcile.h"
#include "tassert.h"

#include <stdint.h>

static const uint32_t GRAY[4] = { 0u, ENC_LEVEL_A, ENC_LEVEL_A | ENC_LEVEL_B, ENC_LEVEL_B };

typedef struct {
    uint32_t pos;      /* index in GRAY */
    int32_t  count;
    enc_decode_t dec;
    int32_t  events;   /* sum of emitted detents */
    int      n_events;
} knob_t;

static void knob_step(knob_t *k, int dir)
{
    k->pos   = (k->pos + 4u + (uint32_t)dir) % 4u;
    k->count += dir;
    int32_t d = enc_decode_feed(&k->dec, k->count);
    k->events += d;
    k->n_events += d < 0 ? -d : d;
}

static void knob_detents(knob_t *k, int dir, int detents)
{
    for (int i = 0; i < detents * (int)k->dec.per_detent; i++)
        knob_step(k, dir);
}

static void knob_open(knob_t *k, int32_t per_detent)
{
    k->pos = 0;
    k->count = 0;
    k->events = 0;
    k->n_events = 0;
    enc_decode_init(&k->dec, per_detent, 0);
}

/* Park on a rest, turn `parked_detents` the counter never sees, resume with the
 * counter holding `stale` (a cleared one, or whatever it had). */
static void park_turn_resume(knob_t *k, int dir, int parked_detents, int32_t stale)
{
    uint32_t ab_park = GRAY[k->pos];
    int moved = dir * parked_detents * (int)k->dec.per_detent;
    k->pos = (uint32_t)((((int)k->pos + moved) % 4 + 4) % 4);

    k->count = stale;
    enc_reconcile(&k->dec, ab_park, GRAY[k->pos], k->count);
}

static void case_ten_detents_after_resume(void)
{
    const int32_t sizes[] = { 2, 4 };
    for (unsigned s = 0; s < 2; s++) {
        for (int parked_dir = -1; parked_dir <= 1; parked_dir += 2) {
            for (int parked_detents = 0; parked_detents <= 5; parked_detents++) {
                for (int turn = -1; turn <= 1; turn += 2) {
                    knob_t k;
                    knob_open(&k, sizes[s]);
                    park_turn_resume(&k, parked_dir, parked_detents, 12345);
                    knob_detents(&k, turn, 10);
                    CHECK_INT(k.events, 10 * turn);
                    CHECK_INT(k.n_events, 10);
                }
            }
        }
    }
}

static void case_counter_cleared_at_resume(void)
{
    const int32_t sizes[] = { 2, 4 };
    for (unsigned s = 0; s < 2; s++) {
        for (int turn = -1; turn <= 1; turn += 2) {
            knob_t k;
            knob_open(&k, sizes[s]);
            park_turn_resume(&k, turn, 3, 0);
            knob_detents(&k, turn, 10);
            CHECK_INT(k.events, 10 * turn);
            CHECK_INT(k.n_events, 10);
        }
    }
}

static void case_stale_count_is_irrelevant(void)
{
    const int32_t stale[] = { -9999, -1, 0, 1, 7, 100001 };
    for (unsigned i = 0; i < 6; i++) {
        for (int turn = -1; turn <= 1; turn += 2) {
            knob_t k;
            knob_open(&k, 4);
            park_turn_resume(&k, turn, 2, stale[i]);
            knob_detents(&k, turn, 10);
            CHECK_INT(k.events, 10 * turn);
        }
    }
}

static void case_resume_mid_detent_lands_on_the_next_rest(void)
{
    /* 4 counts per detent, parked on a rest and resumed 1 transition past it:
     * 3 more CW transitions reach the next rest and emit it. */
    knob_t k;
    knob_open(&k, 4);
    k.pos = 1;
    k.count = 0;
    enc_reconcile(&k.dec, GRAY[0], GRAY[1], k.count);

    knob_step(&k, +1);
    knob_step(&k, +1);
    CHECK_INT(k.events, 0);
    knob_step(&k, +1);
    CHECK_INT(k.events, 1);
}

static void case_gray_position(void)
{
    for (uint32_t i = 0; i < 4; i++)
        CHECK_INT(enc_gray_pos(GRAY[i]), i);
    CHECK_INT(enc_gray_pos(0xfcu | ENC_LEVEL_B), 3);
}

int main(void)
{
    case_gray_position();
    case_ten_detents_after_resume();
    case_counter_cleared_at_resume();
    case_stale_count_is_irrelevant();
    case_resume_mid_detent_lands_on_the_next_rest();
    return t_report("test_enc_reconcile");
}
