/*
 * IR-01 — NEC, RC5/RC5X and Sony SIRC decoders, compiled from the SHIPPED
 * sdk/ir/ir_decode.c. Frames are built here from nominal timings as the
 * kernel would deliver them: marks and spaces as LIRC mode2 samples, the
 * trailing space lost to the idle line, one TIMEOUT sample at the end.
 */

#include "duneos/ir_decode.h"
#include "duneos/lirc_ioctl.h"
#include "tassert.h"

#include <errno.h>
#include <stdint.h>

#define MAXW 160

typedef struct {
    uint32_t w[MAXW];
    size_t   n;
    int      num, den;   /* every duration is scaled by num/den */
} frame_t;

static void start(frame_t *f, int num, int den)
{
    f->n = 0;
    f->num = num;
    f->den = den;
}

static void put(frame_t *f, uint32_t type, uint32_t us)
{
    uint32_t scaled = (uint32_t)((uint64_t)us * (uint64_t)f->num / (uint64_t)f->den);
    if (f->n > 0 && LIRC_MODE2(f->w[f->n - 1]) == type) {
        f->w[f->n - 1] += scaled;
        return;
    }
    f->w[f->n++] = type | scaled;
}

static void mark(frame_t *f, uint32_t us)  { put(f, LIRC_MODE2_PULSE, us); }
static void space(frame_t *f, uint32_t us) { put(f, LIRC_MODE2_SPACE, us); }

/* The receiver never sees the idle line: a trailing space becomes TIMEOUT. */
static void finish(frame_t *f)
{
    if (f->n > 0 && LIRC_IS_SPACE(f->w[f->n - 1])) f->n--;
    f->w[f->n++] = LIRC_MODE2_TIMEOUT | 15000;
}

static void nec_frame(frame_t *f, const uint8_t bytes[4], int num, int den)
{
    start(f, num, den);
    mark(f, 9000);
    space(f, 4500);
    for (int i = 0; i < 4; i++)
        for (int b = 0; b < 8; b++) {
            mark(f, 562);
            space(f, (bytes[i] >> b) & 1 ? 1687 : 562);
        }
    mark(f, 562);
    finish(f);
}

static void nec_repeat(frame_t *f, int num, int den)
{
    start(f, num, den);
    mark(f, 9000);
    space(f, 2250);
    mark(f, 562);
    finish(f);
}

/* drop_halves: how many trailing half-bits the frame loses. */
static void rc5_frame(frame_t *f, int s2, int toggle, int addr, int cmd,
                      int drop_halves, int num, int den)
{
    uint16_t v = (uint16_t)((1u << 13) | ((unsigned)s2 << 12) |
                            ((unsigned)toggle << 11) | ((unsigned)addr << 6) |
                            (unsigned)cmd);
    int halves[28], nh = 0;
    for (int b = 13; b >= 0; b--) {
        int bit = (v >> b) & 1;
        halves[nh++] = bit ? 0 : 1;
        halves[nh++] = bit ? 1 : 0;
    }
    nh -= drop_halves;
    start(f, num, den);
    for (int i = 0; i < nh; i++) {
        if (i == 0 && halves[i] == 0) continue;   /* S1's space is the idle */
        if (halves[i]) mark(f, 889);
        else           space(f, 889);
    }
    finish(f);
}

static void sirc_frame(frame_t *f, uint32_t value, int bits, int num, int den)
{
    start(f, num, den);
    mark(f, 2400);
    space(f, 600);
    for (int b = 0; b < bits; b++) {
        mark(f, (value >> b) & 1 ? 1200 : 600);
        space(f, 600);
    }
    finish(f);
}

static const int scales[][2] = { { 1, 1 }, { 4, 5 }, { 6, 5 } };   /* 1, 0.8, 1.2 */

/* ----- NEC ---------------------------------------------------------------- */

static void test_nec(void)
{
    static const uint8_t std[4] = { 0x04, 0xFB, 0x08, 0xF7 };
    static const uint8_t ext[4] = { 0x04, 0x12, 0x08, 0xF7 };
    static const uint8_t bad[4] = { 0x04, 0xFB, 0x08, 0xF6 };
    frame_t f;
    ir_frame_t out;

    for (size_t s = 0; s < sizeof(scales) / sizeof(scales[0]); s++) {
        nec_frame(&f, std, scales[s][0], scales[s][1]);
        CHECK_INT(ir_decode_nec(f.w, f.n, &out), 0);
        CHECK_INT(out.proto, IR_PROTO_NEC);
        CHECK_INT(out.address, 0x04);
        CHECK_INT(out.command, 0x08);
        CHECK_INT(out.bits, 32);
        CHECK(!out.repeat);
        CHECK_INT(ir_decode(f.w, f.n, &out), 0);
        CHECK_INT(out.proto, IR_PROTO_NEC);

        nec_frame(&f, ext, scales[s][0], scales[s][1]);
        CHECK_INT(ir_decode_nec(f.w, f.n, &out), 0);
        CHECK_INT(out.proto, IR_PROTO_NEC_EXT);
        CHECK_INT(out.address, 0x1204);
        CHECK_INT(out.command, 0x08);
        CHECK_INT(ir_decode(f.w, f.n, &out), 0);
        CHECK_INT(out.proto, IR_PROTO_NEC_EXT);

        nec_repeat(&f, scales[s][0], scales[s][1]);
        CHECK_INT(ir_decode_nec(f.w, f.n, &out), 0);
        CHECK_INT(out.proto, IR_PROTO_NEC);
        CHECK(out.repeat);
        CHECK_INT(out.bits, 0);
        CHECK_INT(ir_decode(f.w, f.n, &out), 0);
        CHECK(out.repeat);
    }

    nec_frame(&f, bad, 1, 1);
    int rc = ir_decode_nec(f.w, f.n, &out);
    CHECK(rc < 0);
    CHECK_INT(rc, -EBADMSG);
    CHECK(ir_decode(f.w, f.n, &out) != 0);
    CHECK(out.proto != IR_PROTO_NEC);

    nec_frame(&f, std, 3, 2);
    CHECK(ir_decode_nec(f.w, f.n, &out) < 0);
    CHECK(ir_decode(f.w, f.n, &out) != 0 || out.proto != IR_PROTO_NEC);
}

static void test_nec_without_timeout_or_with_leading_space(void)
{
    static const uint8_t std[4] = { 0x04, 0xFB, 0x08, 0xF7 };
    frame_t f;
    ir_frame_t out;
    nec_frame(&f, std, 1, 1);
    CHECK_INT(ir_decode_nec(f.w, f.n - 1, &out), 0);

    uint32_t lead[MAXW + 1];
    lead[0] = LIRC_MODE2_SPACE | 20000;
    for (size_t i = 0; i < f.n; i++) lead[i + 1] = f.w[i];
    CHECK_INT(ir_decode_nec(lead, f.n + 1, &out), 0);
    CHECK_INT(out.address, 0x04);
}

/* ----- RC5 ---------------------------------------------------------------- */

static void test_rc5(void)
{
    frame_t f;
    ir_frame_t out;
    for (size_t s = 0; s < sizeof(scales) / sizeof(scales[0]); s++) {
        int num = scales[s][0], den = scales[s][1];

        rc5_frame(&f, 1, 0, 0x05, 0x35, 0, num, den);
        CHECK_INT(ir_decode_rc5(f.w, f.n, &out), 0);
        CHECK_INT(out.proto, IR_PROTO_RC5);
        CHECK_INT(out.address, 0x05);
        CHECK_INT(out.command, 0x35);
        CHECK_INT(out.bits, 14);
        CHECK(!out.toggle);
        CHECK_INT(ir_decode(f.w, f.n, &out), 0);
        CHECK_INT(out.proto, IR_PROTO_RC5);

        rc5_frame(&f, 1, 1, 0x05, 0x35, 0, num, den);
        CHECK_INT(ir_decode_rc5(f.w, f.n, &out), 0);
        CHECK(out.toggle);
        CHECK_INT(out.address, 0x05);
        CHECK_INT(out.command, 0x35);

        rc5_frame(&f, 0, 0, 0x05, 0x35, 0, num, den);
        CHECK_INT(ir_decode_rc5(f.w, f.n, &out), 0);
        CHECK_INT(out.proto, IR_PROTO_RC5X);
        CHECK_INT(out.command, 0x35 + 64);
        CHECK_INT(ir_decode(f.w, f.n, &out), 0);
        CHECK_INT(out.proto, IR_PROTO_RC5X);

        /* A command ending in a 0 bit loses its last half to the idle line. */
        rc5_frame(&f, 1, 0, 0x1F, 0x2A, 0, num, den);
        CHECK_INT(ir_decode_rc5(f.w, f.n, &out), 0);
        CHECK_INT(out.address, 0x1F);
        CHECK_INT(out.command, 0x2A);
    }

    rc5_frame(&f, 1, 0, 0x05, 0x35, 1, 1, 1);
    CHECK(ir_decode_rc5(f.w, f.n, &out) < 0);
    CHECK(ir_decode(f.w, f.n, &out) != 0 || out.proto != IR_PROTO_RC5);
}

/* ----- Sony SIRC ---------------------------------------------------------- */

static void test_sirc(void)
{
    frame_t f;
    ir_frame_t out;
    for (size_t s = 0; s < sizeof(scales) / sizeof(scales[0]); s++) {
        int num = scales[s][0], den = scales[s][1];

        sirc_frame(&f, 0x15u | (0x01u << 7), 12, num, den);
        CHECK_INT(ir_decode_sirc(f.w, f.n, &out), 0);
        CHECK_INT(out.proto, IR_PROTO_SIRC12);
        CHECK_INT(out.command, 0x15);
        CHECK_INT(out.address, 0x01);
        CHECK_INT(out.bits, 12);
        CHECK_INT(ir_decode(f.w, f.n, &out), 0);
        CHECK_INT(out.proto, IR_PROTO_SIRC12);

        sirc_frame(&f, 0x15u | (0x8Au << 7), 15, num, den);
        CHECK_INT(ir_decode_sirc(f.w, f.n, &out), 0);
        CHECK_INT(out.proto, IR_PROTO_SIRC15);
        CHECK_INT(out.command, 0x15);
        CHECK_INT(out.address, 0x8A);
        CHECK_INT(out.bits, 15);
        CHECK_INT(ir_decode(f.w, f.n, &out), 0);
        CHECK_INT(out.proto, IR_PROTO_SIRC15);

        sirc_frame(&f, 0x15u | (0x01u << 7) | (0x5Au << 12), 20, num, den);
        CHECK_INT(ir_decode_sirc(f.w, f.n, &out), 0);
        CHECK_INT(out.proto, IR_PROTO_SIRC20);
        CHECK_INT(out.command, 0x15);
        CHECK_INT(out.address, 0x01);
        CHECK_INT(out.extended, 0x5A);
        CHECK_INT(out.bits, 20);
        CHECK_INT(ir_decode(f.w, f.n, &out), 0);
        CHECK_INT(out.proto, IR_PROTO_SIRC20);
    }

    sirc_frame(&f, 0x15u, 13, 1, 1);
    CHECK(ir_decode_sirc(f.w, f.n, &out) < 0);
}

/* Two SIRC20 frames, all ones, on the 45 ms Sony period: the gap between them
 * is 45000 - 38400 = 6600 µs, shorter than any timeout that keeps NEC's 9 ms
 * mark inside one capture, so both arrive in one capture. */
static void test_sirc20_repeats_in_one_capture(void)
{
    frame_t f;
    ir_frame_t out;
    start(&f, 1, 1);
    for (int rep = 0; rep < 3; rep++) {
        mark(&f, 2400);
        space(&f, 600);
        for (int b = 0; b < 20; b++) {
            mark(&f, 1200);
            space(&f, b + 1 < 20 ? 600 : 6600);
        }
    }
    finish(&f);
    CHECK_INT(ir_decode_sirc(f.w, f.n, &out), 0);
    CHECK_INT(out.proto, IR_PROTO_SIRC20);
    CHECK_INT(out.command, 0x7F);
    CHECK_INT(out.address, 0x1F);
    CHECK_INT(out.extended, 0xFF);
    CHECK_INT(ir_decode(f.w, f.n, &out), 0);
    CHECK_INT(out.proto, IR_PROTO_SIRC20);
}

/* The same repeats sent fast: at 0.9x and 0.8x the 6600 µs gap drops under
 * the decoders' 6000 µs frame split, so collect() keeps every frame and sirc()
 * must decode the leading one from its own runs. Mixed bits, so a frame
 * boundary misread shifts the value. */
static void test_sirc20_fast_repeats_merged(void)
{
    static const int fast[][2] = { { 9, 10 }, { 4, 5 } };
    const uint32_t value = 0x15u | (0x01u << 7) | (0x5Au << 12);
    for (size_t s = 0; s < sizeof(fast) / sizeof(fast[0]); s++) {
        frame_t f;
        ir_frame_t out;
        start(&f, fast[s][0], fast[s][1]);
        for (int rep = 0; rep < 3; rep++) {
            mark(&f, 2400);
            space(&f, 600);
            for (int b = 0; b < 20; b++) {
                mark(&f, (value >> b) & 1u ? 1200 : 600);
                space(&f, b + 1 < 20 ? 600 : 6600);
            }
        }
        finish(&f);
        CHECK_INT(ir_decode_sirc(f.w, f.n, &out), 0);
        CHECK_INT(out.proto, IR_PROTO_SIRC20);
        CHECK_INT(out.command, 0x15);
        CHECK_INT(out.address, 0x01);
        CHECK_INT(out.extended, 0x5A);
        CHECK_INT(out.bits, 20);
        CHECK_INT(ir_decode(f.w, f.n, &out), 0);
        CHECK_INT(out.proto, IR_PROTO_SIRC20);
    }
}

static void test_default_timeout_bounds(void)
{
    /* Above NEC's 9 ms leading mark at +25 %, the RMT ends a capture on a
     * run of either level; below the 15 ms minimum gap between SIRC15
     * repeats (45 ms period - 30 ms longest frame). */
    CHECK(LIRC_DUNEOS_TIMEOUT_DEFAULT_US > 9000u * 5 / 4);
    CHECK(LIRC_DUNEOS_TIMEOUT_DEFAULT_US < 15000u);
    CHECK(LIRC_DUNEOS_TIMEOUT_DEFAULT_US <= LIRC_DUNEOS_TIMEOUT_MAX_US);
}

/* ----- dispatch ----------------------------------------------------------- */

static void test_dispatch_unknown_and_errors(void)
{
    frame_t f;
    ir_frame_t out;
    start(&f, 1, 1);
    for (int i = 0; i < 10; i++) {
        mark(&f, 300);
        space(&f, 300);
    }
    finish(&f);
    CHECK_INT(ir_decode(f.w, f.n, &out), IR_DECODE_UNKNOWN);
    CHECK_INT(out.proto, IR_PROTO_UNKNOWN);
    CHECK(IR_DECODE_UNKNOWN > 0);

    CHECK_INT(ir_decode(f.w, 0, &out), -EINVAL);
    CHECK_INT(ir_decode(NULL, 4, &out), -EINVAL);
    CHECK_INT(ir_decode(f.w, f.n, NULL), -EINVAL);
    CHECK_INT(ir_decode_nec(f.w, 0, &out), -EINVAL);
    CHECK_INT(ir_decode_rc5(f.w, f.n, NULL), -EINVAL);
    CHECK_INT(ir_decode_sirc(NULL, 1, &out), -EINVAL);

    uint32_t only_timeout = LIRC_MODE2_TIMEOUT | 15000;
    CHECK_INT(ir_decode(&only_timeout, 1, &out), IR_DECODE_UNKNOWN);
}

static void test_names(void)
{
    CHECK_STR(ir_proto_name(IR_PROTO_NEC), "NEC");
    CHECK_STR(ir_proto_name(IR_PROTO_NEC_EXT), "NEC-ext");
    CHECK_STR(ir_proto_name(IR_PROTO_RC5), "RC5");
    CHECK_STR(ir_proto_name(IR_PROTO_RC5X), "RC5X");
    CHECK_STR(ir_proto_name(IR_PROTO_SIRC12), "SIRC12");
    CHECK_STR(ir_proto_name(IR_PROTO_SIRC15), "SIRC15");
    CHECK_STR(ir_proto_name(IR_PROTO_SIRC20), "SIRC20");
    CHECK_STR(ir_proto_name(IR_PROTO_UNKNOWN), "unknown");
}

int main(void)
{
    test_nec();
    test_nec_without_timeout_or_with_leading_space();
    test_rc5();
    test_sirc();
    test_sirc20_repeats_in_one_capture();
    test_sirc20_fast_repeats_merged();
    test_default_timeout_bounds();
    test_dispatch_unknown_and_errors();
    test_names();
    return t_report("test_ir_decode");
}
