/*
 * tvbgone — the app's pure half, compiled from the shipped source: the built-in
 * power-code table and the sweep cursor. The table is encoded with the SHIPPED
 * sdk/ir/ir_encode.c and fed straight back through the SHIPPED decoder
 * (sdk/ir/ir_decode.c); nothing here reads a generated artefact (LEG-38).
 *
 *   AC4 — every entry encodes to 1..IR_ENCODE_MAX_WORDS words, no -errno.
 *   AC5 — every NEC/RC5/SIRC entry round-trips to the same proto/addr/command.
 *   AC6 — the sweep cursor visits each entry once in order, then completes;
 *         an abort leaves the cursor put; a new sweep restarts from 0.
 */

#include "tvbgone_model.h"

#include "duneos/ir_decode.h"
#include "duneos/ir_encode.h"
#include "duneos/lirc_ioctl.h"
#include "tassert.h"

#include <stdint.h>

static int same(const ir_frame_t *a, const ir_frame_t *b)
{
    return a->proto == b->proto && a->address == b->address &&
           a->command == b->command && a->extended == b->extended &&
           a->bits == b->bits && a->repeat == b->repeat &&
           a->toggle == b->toggle;
}

static int is_parsed_proto(ir_proto_t p)
{
    switch (p) {
    case IR_PROTO_NEC:
    case IR_PROTO_NEC_EXT:
    case IR_PROTO_RC5:
    case IR_PROTO_RC5X:
    case IR_PROTO_SIRC12:
    case IR_PROTO_SIRC15:
    case IR_PROTO_SIRC20:
        return 1;
    default:
        return 0;
    }
}

/* AC4 — the table is non-empty and every entry encodes to a valid mode2 run. */
static void test_encode_all(void)
{
    CHECK(TVBGONE_CODE_COUNT > 0);
    CHECK(TVBGONE_CODE_COUNT >= 30);   /* Q1 default: a curated ~40-entry set */

    for (size_t i = 0; i < TVBGONE_CODE_COUNT; i++) {
        const tvbgone_code_t *c = &TVBGONE_CODES[i];
        CHECK(c->label != NULL && c->label[0] != '\0');

        uint32_t words[IR_ENCODE_MAX_WORDS];
        int n = ir_encode(&c->frame, words, IR_ENCODE_MAX_WORDS);
        CHECK(n >= 1 && n <= IR_ENCODE_MAX_WORDS);
        if (n < 1)
            fprintf(stderr, "    [%zu] %s encode -> %d\n", i, c->label, n);

        /* The carrier a code is sent at is always a legal IR range. */
        uint32_t hz = tvbgone_carrier_hz(c->frame.proto);
        CHECK(hz == 36000u || hz == 38000u);
        CHECK_INT(tvbgone_duty_pct(c->frame.proto), 33);
    }
}

/* AC5 — every NEC/RC5/SIRC entry round-trips through the shipped decoder. */
static void test_roundtrip_all(void)
{
    for (size_t i = 0; i < TVBGONE_CODE_COUNT; i++) {
        const tvbgone_code_t *c = &TVBGONE_CODES[i];
        CHECK(is_parsed_proto(c->frame.proto));   /* parsed-only, no raw */
        if (!is_parsed_proto(c->frame.proto)) continue;

        uint32_t words[IR_ENCODE_MAX_WORDS];
        int n = ir_encode(&c->frame, words, IR_ENCODE_MAX_WORDS);
        CHECK(n > 0);
        if (n <= 0) continue;

        /* A real emitter starts and ends on a mark. */
        CHECK(LIRC_IS_PULSE(words[0]));
        CHECK(LIRC_IS_PULSE(words[n - 1]));

        ir_frame_t out;
        int rc = ir_decode(words, (size_t)n, &out);
        CHECK_INT(rc, 0);
        CHECK_INT(out.proto, c->frame.proto);
        CHECK_INT(out.address, c->frame.address);
        CHECK_INT(out.command, c->frame.command);
        CHECK(same(&c->frame, &out));
        if (!same(&c->frame, &out))
            fprintf(stderr, "    [%zu] %s proto %d/%d addr %04x/%04x "
                            "cmd %04x/%04x ext %02x/%02x tgl %d/%d\n",
                    i, c->label, c->frame.proto, out.proto,
                    c->frame.address, out.address, c->frame.command,
                    out.command, c->frame.extended, out.extended,
                    c->frame.toggle, out.toggle);
    }
}

/* AC6 — the cursor visits each entry exactly once, in order, then completes. */
static void test_sweep_visits_each(void)
{
    int N = (int)TVBGONE_CODE_COUNT;
    tvbgone_sweep_t s;
    tvbgone_sweep_init(&s, N);

    CHECK_INT(tvbgone_sweep_sent(&s), 0);
    CHECK(!tvbgone_sweep_done(&s));

    for (int i = 0; i < N; i++) {
        CHECK(!tvbgone_sweep_done(&s));
        CHECK_INT(tvbgone_sweep_current(&s), i);
        tvbgone_sweep_advance(&s);
        CHECK_INT(tvbgone_sweep_sent(&s), i + 1);
    }

    CHECK(tvbgone_sweep_done(&s));
    CHECK_INT(tvbgone_sweep_current(&s), -1);

    /* Advancing past the end is a no-op: completion is stable. */
    tvbgone_sweep_advance(&s);
    CHECK_INT(tvbgone_sweep_sent(&s), N);
    CHECK(tvbgone_sweep_done(&s));
}

/* AC6 — an abort at index k leaves the cursor at k and never advances itself. */
static void test_sweep_abort_holds(void)
{
    int N = (int)TVBGONE_CODE_COUNT;
    for (int k = 0; k <= N; k++) {
        tvbgone_sweep_t s;
        tvbgone_sweep_init(&s, N);
        for (int i = 0; i < k; i++) tvbgone_sweep_advance(&s);

        /* The user aborts here — nothing else calls advance. */
        CHECK_INT(tvbgone_sweep_sent(&s), k);
        if (k < N) {
            CHECK_INT(tvbgone_sweep_current(&s), k);
            CHECK(!tvbgone_sweep_done(&s));
        } else {
            CHECK_INT(tvbgone_sweep_current(&s), -1);
            CHECK(tvbgone_sweep_done(&s));
        }
        /* Re-reading the cursor must not move it. */
        CHECK_INT(tvbgone_sweep_current(&s), k < N ? k : -1);
        CHECK_INT(tvbgone_sweep_sent(&s), k);
    }
}

/* AC6 — a new sweep restarts from 0 regardless of where the last one stopped. */
static void test_sweep_restart(void)
{
    int N = (int)TVBGONE_CODE_COUNT;
    tvbgone_sweep_t s;
    tvbgone_sweep_init(&s, N);
    tvbgone_sweep_advance(&s);
    tvbgone_sweep_advance(&s);
    CHECK_INT(tvbgone_sweep_sent(&s), 2);

    tvbgone_sweep_init(&s, N);
    CHECK_INT(tvbgone_sweep_sent(&s), 0);
    CHECK_INT(tvbgone_sweep_current(&s), 0);
    CHECK(!tvbgone_sweep_done(&s));

    /* An empty sweep is complete at once, with no current entry. */
    tvbgone_sweep_init(&s, 0);
    CHECK(tvbgone_sweep_done(&s));
    CHECK_INT(tvbgone_sweep_current(&s), -1);
    CHECK_INT(tvbgone_sweep_sent(&s), 0);
}

int main(void)
{
    test_encode_all();
    test_roundtrip_all();
    test_sweep_visits_each();
    test_sweep_abort_holds();
    test_sweep_restart();
    return t_report("test_tvbgone");
}
