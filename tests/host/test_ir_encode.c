/*
 * IR-02 — the shipped userspace encoders, compiled from sdk/ir/ir_encode.c.
 *
 * Each frame in the table is encoded to LIRC mode2 words and fed straight back
 * through the SHIPPED decoder (sdk/ir/ir_decode.c); the round trip must land
 * on the frame it started from. The test builds both sides, so nothing here
 * reads a generated artefact (LEG-38).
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
           a->command == b->command && a->extended == b->extended &&
           a->bits == b->bits && a->repeat == b->repeat &&
           a->toggle == b->toggle;
}

static void roundtrip(const ir_frame_t *in)
{
    uint32_t words[IR_ENCODE_MAX_WORDS];
    int n = ir_encode(in, words, IR_ENCODE_MAX_WORDS);
    CHECK(n > 0);
    if (n <= 0) return;

    /* The first and last words are a pulse: a real emitter starts and ends on
     * a mark, the idle line carrying everything between frames. */
    CHECK(LIRC_IS_PULSE(words[0]));
    CHECK(LIRC_IS_PULSE(words[n - 1]));

    ir_frame_t out;
    int rc = ir_decode(words, (size_t)n, &out);
    CHECK_INT(rc, 0);
    CHECK(same(in, &out));
    if (!same(in, &out))
        fprintf(stderr, "    proto %d/%d addr %04x/%04x cmd %04x/%04x "
                        "ext %02x/%02x bits %u/%u rpt %d/%d tgl %d/%d\n",
                in->proto, out.proto, in->address, out.address,
                in->command, out.command, in->extended, out.extended,
                in->bits, out.bits, in->repeat, out.repeat,
                in->toggle, out.toggle);
}

static void test_roundtrip_table(void)
{
    const ir_frame_t frames[] = {
        { .proto = IR_PROTO_NEC,     .address = 0x04, .command = 0x08, .bits = 32 },
        { .proto = IR_PROTO_NEC,     .address = 0x00, .command = 0xFF, .bits = 32 },
        { .proto = IR_PROTO_NEC_EXT, .address = 0x1234, .command = 0x56, .bits = 32 },
        { .proto = IR_PROTO_NEC_EXT, .address = 0xAB12, .command = 0x01, .bits = 32 },
        { .proto = IR_PROTO_NEC,     .repeat = true,  .bits = 0 },
        { .proto = IR_PROTO_RC5,     .address = 0x05, .command = 0x0B, .bits = 14 },
        { .proto = IR_PROTO_RC5,     .address = 0x1F, .command = 0x00, .bits = 14, .toggle = true },
        { .proto = IR_PROTO_RC5X,    .address = 0x14, .command = 0x40, .bits = 14 },
        { .proto = IR_PROTO_RC5X,    .address = 0x03, .command = 0x7F, .bits = 14, .toggle = true },
        { .proto = IR_PROTO_SIRC12,  .address = 0x01, .command = 0x12, .bits = 12 },
        { .proto = IR_PROTO_SIRC15,  .address = 0x9A, .command = 0x55, .bits = 15 },
        { .proto = IR_PROTO_SIRC20,  .address = 0x1A, .command = 0x33, .extended = 0xC4, .bits = 20 },
    };
    for (size_t i = 0; i < sizeof(frames) / sizeof(frames[0]); i++)
        roundtrip(&frames[i]);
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
