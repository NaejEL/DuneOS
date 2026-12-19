/*
 * IR-02, IR-03 — the shipped userspace encoders, compiled from sdk/ir/ir_encode.c.
 *
 * Each frame in the table is encoded to LIRC mode2 words and fed straight back
 * through the SHIPPED decoder (sdk/ir/ir_decode.c); the round trip must land
 * on the frame it started from, at nominal timing and with every mark and
 * space scaled by 0.8 and by 1.2. The table holds every one of the fourteen
 * Flipper protocols with the smallest and largest address and command each
 * carries, and the test fails when a protocol is missing from it. The test
 * builds both sides, so nothing here reads a generated artefact (LEG-38).
 */

#include "duneos/ir_decode.h"
#include "duneos/ir_encode.h"
#include "duneos/lirc_ioctl.h"
#include "tassert.h"

#include <errno.h>
#include <stdint.h>

static int same(const ir_frame_t *a, const ir_frame_t *b)
{
    return a->proto == b->proto && a->address == b->address &&
           a->command == b->command && a->bits == b->bits &&
           a->repeat == b->repeat && a->toggle == b->toggle;
}

static unsigned frame_bits(ir_proto_t p)
{
    switch (p) {
    case IR_PROTO_NEC: case IR_PROTO_NEC_EXT: case IR_PROTO_SAMSUNG32: return 32;
    case IR_PROTO_NEC42: case IR_PROTO_NEC42_EXT: return 42;
    case IR_PROTO_RC5: case IR_PROTO_RC5X: return 14;
    case IR_PROTO_RC6: return 21;
    case IR_PROTO_SIRC12: return 12;
    case IR_PROTO_SIRC15: return 15;
    case IR_PROTO_SIRC20: return 20;
    case IR_PROTO_KASEIKYO: return 48;
    case IR_PROTO_RCA: return 24;
    case IR_PROTO_PIONEER: return 33;
    default: return 0;
    }
}

static int seen[IR_PROTO_COUNT];

static uint32_t scaled(uint32_t word, int num, int den)
{
    uint32_t us = LIRC_VALUE(word);
    return (word & ~(uint32_t)LIRC_VALUE_MASK) |
           (uint32_t)((uint64_t)us * (uint64_t)num / (uint64_t)den);
}

static void roundtrip(const ir_frame_t *in)
{
    static const int scales[][2] = { { 1, 1 }, { 4, 5 }, { 6, 5 } };
    uint32_t words[IR_ENCODE_MAX_WORDS];
    int n = ir_encode(in, words, IR_ENCODE_MAX_WORDS);
    CHECK(n > 0);
    if (n <= 0) return;
    seen[in->proto] = 1;

    /* The first and last words are a pulse: a real emitter starts and ends on
     * a mark, the idle line carrying everything between frames. */
    CHECK(LIRC_IS_PULSE(words[0]));
    CHECK(LIRC_IS_PULSE(words[n - 1]));

    ir_frame_t want = *in;
    want.bits = (uint8_t)frame_bits(in->proto);
    if (in->repeat) want.bits = 0;

    for (size_t s = 0; s < sizeof(scales) / sizeof(scales[0]); s++) {
        uint32_t w[IR_ENCODE_MAX_WORDS];
        for (int i = 0; i < n; i++) w[i] = scaled(words[i], scales[s][0], scales[s][1]);

        ir_frame_t out;
        int rc = ir_decode(w, (size_t)n, &out);
        CHECK_INT(rc, 0);
        CHECK(same(&want, &out));
        if (!same(&want, &out))
            fprintf(stderr, "    scale %d/%d proto %d/%d addr %x/%x cmd %x/%x "
                            "bits %u/%u rpt %d/%d tgl %d/%d\n",
                    scales[s][0], scales[s][1], want.proto, out.proto,
                    want.address, out.address, want.command, out.command,
                    want.bits, out.bits, want.repeat, out.repeat,
                    want.toggle, out.toggle);

        /* One decoder claims it, and no other one does. */
        for (int p = IR_PROTO_NEC; p < IR_PROTO_COUNT; p++) {
            int one = ir_decode_proto((ir_proto_t)p, w, (size_t)n, &out);
            CHECK_INT(one == 0, p == (int)in->proto);
        }
    }
}

static void test_roundtrip_table(void)
{
    const ir_frame_t frames[] = {
        { .proto = IR_PROTO_NEC,     .address = 0x04, .command = 0x08 },
        { .proto = IR_PROTO_NEC,     .address = 0x00, .command = 0xFF },
        { .proto = IR_PROTO_NEC,     .address = 0xFF, .command = 0x00 },
        { .proto = IR_PROTO_NEC,     .repeat = true },
        { .proto = IR_PROTO_NEC_EXT, .address = 0x1234, .command = 0x0056 },
        { .proto = IR_PROTO_NEC_EXT, .address = 0x0000, .command = 0x0000 },
        { .proto = IR_PROTO_NEC_EXT, .address = 0xFFFF, .command = 0xFFFF },
        { .proto = IR_PROTO_NEC42,   .address = 0x0000, .command = 0x00 },
        { .proto = IR_PROTO_NEC42,   .address = 0x1FFF, .command = 0xFF },
        { .proto = IR_PROTO_NEC42,   .address = 0x0AAA, .command = 0x5C },
        { .proto = IR_PROTO_NEC42_EXT, .address = 0x0000000, .command = 0x0000 },
        { .proto = IR_PROTO_NEC42_EXT, .address = 0x3FFFFFF, .command = 0xFFFF },
        { .proto = IR_PROTO_NEC42_EXT, .address = 0x1234567, .command = 0xA5C3 },
        { .proto = IR_PROTO_SAMSUNG32, .address = 0x00, .command = 0x00 },
        { .proto = IR_PROTO_SAMSUNG32, .address = 0x07, .command = 0x02 },
        { .proto = IR_PROTO_SAMSUNG32, .address = 0xFF, .command = 0xFF },
        { .proto = IR_PROTO_RC5,     .address = 0x00, .command = 0x00 },
        { .proto = IR_PROTO_RC5,     .address = 0x1F, .command = 0x3F, .toggle = true },
        { .proto = IR_PROTO_RC5,     .address = 0x05, .command = 0x0B },
        { .proto = IR_PROTO_RC5X,    .address = 0x14, .command = 0x00 },
        { .proto = IR_PROTO_RC5X,    .address = 0x03, .command = 0x3F, .toggle = true },
        { .proto = IR_PROTO_RC5X,    .address = 0x1F, .command = 0x2A },
        { .proto = IR_PROTO_RC6,     .address = 0x00, .command = 0x00 },
        { .proto = IR_PROTO_RC6,     .address = 0xFF, .command = 0xFF, .toggle = true },
        { .proto = IR_PROTO_RC6,     .address = 0x0A, .command = 0x0C },
        { .proto = IR_PROTO_SIRC12,  .address = 0x00, .command = 0x00 },
        { .proto = IR_PROTO_SIRC12,  .address = 0x1F, .command = 0x7F },
        { .proto = IR_PROTO_SIRC12,  .address = 0x01, .command = 0x12 },
        { .proto = IR_PROTO_SIRC15,  .address = 0x00, .command = 0x00 },
        { .proto = IR_PROTO_SIRC15,  .address = 0xFF, .command = 0x7F },
        { .proto = IR_PROTO_SIRC15,  .address = 0x9A, .command = 0x55 },
        { .proto = IR_PROTO_SIRC20,  .address = 0x0000, .command = 0x00 },
        { .proto = IR_PROTO_SIRC20,  .address = 0x1FFF, .command = 0x7F },
        { .proto = IR_PROTO_SIRC20,  .address = 0x0C5A, .command = 0x33 },
        { .proto = IR_PROTO_KASEIKYO, .address = 0x0000000, .command = 0x000 },
        { .proto = IR_PROTO_KASEIKYO, .address = 0x3FFFFFF, .command = 0x3FF },
        { .proto = IR_PROTO_KASEIKYO, .address = 0x00200280, .command = 0x3D0 },
        { .proto = IR_PROTO_RCA,     .address = 0x0, .command = 0x00 },
        { .proto = IR_PROTO_RCA,     .address = 0xF, .command = 0xFF },
        { .proto = IR_PROTO_RCA,     .address = 0x5, .command = 0x2A },
        { .proto = IR_PROTO_PIONEER, .address = 0x00, .command = 0x00 },
        { .proto = IR_PROTO_PIONEER, .address = 0xFF, .command = 0xFF },
        { .proto = IR_PROTO_PIONEER, .address = 0x31, .command = 0x1C },
    };
    for (size_t i = 0; i < sizeof(frames) / sizeof(frames[0]); i++)
        roundtrip(&frames[i]);

    for (int p = IR_PROTO_NEC; p < IR_PROTO_COUNT; p++) {
        CHECK(seen[p]);
        if (!seen[p]) fprintf(stderr, "    protocol %s has no row\n", ir_proto_name((ir_proto_t)p));
    }
}

static void test_encode_errors(void)
{
    ir_frame_t f = { .proto = IR_PROTO_NEC, .address = 4, .command = 8, .bits = 32 };
    uint32_t words[IR_ENCODE_MAX_WORDS];

    CHECK_INT(ir_encode(NULL, words, IR_ENCODE_MAX_WORDS), -EINVAL);
    CHECK_INT(ir_encode(&f, NULL, IR_ENCODE_MAX_WORDS), -EINVAL);
    /* NEC needs 67 words: a buffer of 10 overflows. */
    CHECK_INT(ir_encode(&f, words, 10), -EINVAL);

    ir_frame_t unknown = { .proto = IR_PROTO_UNKNOWN };
    CHECK_INT(ir_encode(&unknown, words, IR_ENCODE_MAX_WORDS), -EINVAL);
    ir_frame_t out_of_range = { .proto = IR_PROTO_COUNT };
    CHECK_INT(ir_encode(&out_of_range, words, IR_ENCODE_MAX_WORDS), -EINVAL);

    /* The longest frame fits IR_ENCODE_MAX_WORDS with room to spare. */
    ir_frame_t kas = { .proto = IR_PROTO_KASEIKYO, .address = 1, .command = 1 };
    int n = ir_encode(&kas, words, IR_ENCODE_MAX_WORDS);
    CHECK_INT(n, 99);
    CHECK(n <= IR_ENCODE_MAX_WORDS);
}

/* AC7 — the raw-durations helper tags alternating pulse/space, first a pulse. */
static void test_encode_raw(void)
{
    const uint32_t durs[] = { 9000, 4500, 560, 560, 560, 1690 };
    const size_t   n = sizeof(durs) / sizeof(durs[0]);
    uint32_t out[16];

    int rc = ir_encode_raw(durs, n, out, 16);
    CHECK_INT(rc, (int)n);
    for (size_t i = 0; i < n; i++) {
        if (i % 2 == 0) CHECK(LIRC_IS_PULSE(out[i]));
        else            CHECK(LIRC_IS_SPACE(out[i]));
        CHECK_INT(LIRC_VALUE(out[i]), durs[i]);
    }

    CHECK_INT(ir_encode_raw(NULL, n, out, 16), -EINVAL);
    CHECK_INT(ir_encode_raw(durs, 0, out, 16), -EINVAL);
    CHECK_INT(ir_encode_raw(durs, n, out, 2), -EINVAL);
}

int main(void)
{
    test_roundtrip_table();
    test_encode_errors();
    test_encode_raw();
    return t_report("test_ir_encode");
}
