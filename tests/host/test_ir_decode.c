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
#include <string.h>

#define MAXW 160
#define IR_RC5_HALF_TEST 889u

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
        CHECK_INT(out.command, 0xF708);   /* NECext carries all 16 command bits */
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

    /* The address is its own inverse pair, the command is not: the frame is
     * NECext, as on Flipper, never an NEC with a wrong command. */
    nec_frame(&f, bad, 1, 1);
    CHECK_INT(ir_decode_nec(f.w, f.n, &out), 0);
    CHECK_INT(out.proto, IR_PROTO_NEC_EXT);
    CHECK_INT(out.address, 0xFB04);
    CHECK_INT(out.command, 0xF608);
    CHECK_INT(ir_decode_proto(IR_PROTO_NEC, f.w, f.n, &out), -ENOMSG);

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
        CHECK_INT(out.command, 0x35);   /* Flipper's RC5X command is 6 bits */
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
        CHECK_INT(out.address, 0x01 | (0x5A << 5));   /* SIRC20's 13-bit address */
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
    CHECK_INT(out.address, 0x1FFF);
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
        CHECK_INT(out.address, 0x01 | (0x5A << 5));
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

/* ----- AC3: reference vectors, one per protocol --------------------------- */

/* A frame given as the bit string a protocol document prints, sent in the
 * order written (MSB-first codes, or the LSB-first fields spelt out), so the
 * decoder is checked against a source that does not go through the encoder. */
static void pdm_bits(frame_t *f, uint32_t hm, uint32_t hs, uint32_t bm,
                     uint32_t one, uint32_t zero, const char *bits)
{
    start(f, 1, 1);
    mark(f, hm);
    space(f, hs);
    for (const char *p = bits; *p; p++) {
        if (*p == ' ') continue;
        mark(f, bm);
        space(f, *p == '1' ? one : zero);
    }
    mark(f, bm);
    finish(f);
}

/* The code printed MSB-first as `nbits` bits: how IRremote and LIRC list it. */
static void code_bits(char *out, uint64_t code, int nbits)
{
    for (int i = 0; i < nbits; i++)
        out[i] = ((code >> (nbits - 1 - i)) & 1) ? '1' : '0';
    out[nbits] = '\0';
}

static void expect(const frame_t *f, ir_proto_t proto, uint32_t addr, uint32_t cmd)
{
    ir_frame_t out;
    CHECK_INT(ir_decode(f->w, f->n, &out), 0);
    CHECK_INT(out.proto, proto);
    CHECK_INT(out.address, addr);
    CHECK_INT(out.command, cmd);
    CHECK_INT(ir_decode_proto(proto, f->w, f->n, &out), 0);
}

/* Manchester bits of RC5 and RC6, `unit` per half-bit; a 'T' doubles the width
 * of the next bit (RC6's toggle). */
static void manchester(frame_t *f, const char *bits, uint32_t unit,
                       int one_is_mark_first)
{
    int wide = 0;
    for (const char *p = bits; *p; p++) {
        if (*p == ' ') continue;
        if (*p == 'T') { wide = 1; continue; }
        uint32_t u = wide ? 2 * unit : unit;
        int first_mark = (*p == '1') == (one_is_mark_first != 0);
        if (first_mark) { mark(f, u); space(f, u); }
        else            { space(f, u); mark(f, u); }
        wide = 0;
    }
}

static void test_reference_vectors(void)
{
    frame_t f;
    char bits[72];

    /* NEC: LG TV power, the 32-bit code 0x20DF10EF (LIRC lg remotes, the
     * Arduino-IRremote NEC examples): Flipper address 04, command 08. */
    code_bits(bits, 0x20DF10EFu, 32);
    pdm_bits(&f, 9000, 4500, 562, 1687, 562, bits);
    expect(&f, IR_PROTO_NEC, 0x04, 0x08);

    /* Samsung32: Samsung TV power, 0xE0E040BF (IRremote Samsung examples;
     * Flipper's own Samsung32 files read address 07, command 02). */
    code_bits(bits, 0xE0E040BFu, 32);
    pdm_bits(&f, 4500, 4500, 550, 1650, 550, bits);
    expect(&f, IR_PROTO_SAMSUNG32, 0x07, 0x02);

    /* Kaseikyo: Panasonic TV power, vendor 0x4004 / data 0x0100BCBD in
     * IRremote's notation (the 48-bit code 0x40040100BCBD), which Flipper
     * lists as address 80 02 20 00, command D0 03 00 00. */
    code_bits(bits, 0x40040100BCBDull, 48);
    pdm_bits(&f, 3456, 1728, 432, 1296, 432, bits);
    expect(&f, IR_PROTO_KASEIKYO, 0x00200280, 0x3D0);

    /* NECext: address bytes 87 7C, command bytes 0B F4 on the wire. The layout
     * (16-bit address, 16-bit command, no inverse check) is the one in
     * Flipper's infrared_decoder_nec.c, read as a reference; each wire byte
     * is written LSB-first. */
    pdm_bits(&f, 9000, 4500, 562, 1687, 562,
             "11100001 00111110 11010000 00101111");
    expect(&f, IR_PROTO_NEC_EXT, 0x7C87, 0xF40B);

    /* NEC42: 13-bit address 0x0AAA and 8-bit command 0x5C, each followed by
     * its inverse (the same Flipper source), LSB-first. */
    {
        uint64_t a = 0x0AAA, c = 0x5C;
        uint64_t v = a | (~a & 0x1FFF) << 13 | c << 26 | (~c & 0xFF) << 34;
        char lsb[48];
        for (int i = 0; i < 42; i++) lsb[i] = ((v >> i) & 1) ? '1' : '0';
        lsb[42] = '\0';
        pdm_bits(&f, 9000, 4500, 562, 1687, 562, lsb);
        expect(&f, IR_PROTO_NEC42, 0x0AAA, 0x5C);

        /* A command whose inverse field is wrong makes it the extended form:
         * a 26-bit address and a 16-bit command. */
        v = a | (~a & 0x1FFF) << 13 | c << 26;
        for (int i = 0; i < 42; i++) lsb[i] = ((v >> i) & 1) ? '1' : '0';
        pdm_bits(&f, 9000, 4500, 562, 1687, 562, lsb);
        expect(&f, IR_PROTO_NEC42_EXT, 0x0AAA | ((~0x0AAAu & 0x1FFF) << 13), 0x5C);
    }

    /* RCA: 4-bit address 0x5, 8-bit command 0x2A, each followed by its
     * inverse; the 4000/4000 header and 500/2000/1000 bits are RCA's
     * (sbprojects.net/knowledge/ir/rca.php), the field order is Flipper's
     * infrared_decoder_rca.c, LSB-first. */
    pdm_bits(&f, 4000, 4000, 500, 2000, 1000, "1010 01010100 0101 10101011");
    expect(&f, IR_PROTO_RCA, 0x5, 0x2A);

    /* Pioneer: address 0x31, command 0x1C and their inverses, then the extra
     * zero bit; 8500/4225 header (Flipper's infrared_protocol_pioneer_i.h). */
    pdm_bits(&f, 8500, 4225, 500, 1500, 500,
             "10001100 01110011 00111000 11000111 0");
    expect(&f, IR_PROTO_PIONEER, 0x31, 0x1C);

    /* RC5: Philips standby, address 0, command 12 (sbprojects.net/knowledge/
     * ir/rc5.php): S1 S2 T, 5 address bits, 6 command bits; 1 is space-mark. */
    start(&f, 1, 1);
    manchester(&f, "1 1 0 00000 001100", IR_RC5_HALF_TEST, 0);
    finish(&f);
    expect(&f, IR_PROTO_RC5, 0x00, 0x0C);

    /* RC5X: the same with S2 = 0, the inverted seventh command bit. */
    start(&f, 1, 1);
    manchester(&f, "1 0 0 00000 001100", IR_RC5_HALF_TEST, 0);
    finish(&f);
    expect(&f, IR_PROTO_RC5X, 0x00, 0x0C);

    /* RC6: Philips standby, mode 0, address 0, command 0x0C (sbprojects.net/
     * knowledge/ir/rc6.php): leader 2666/889, start 1, mode 000, a double-
     * width toggle, 8 + 8 bits; 1 is mark-space. */
    start(&f, 1, 1);
    mark(&f, 2666);
    space(&f, 889);
    manchester(&f, "1 000 T0 00000000 00001100", 444, 1);
    finish(&f);
    expect(&f, IR_PROTO_RC6, 0x00, 0x0C);

    /* SIRC: Sony TV power, command 21, device 1 (sbprojects.net/knowledge/ir/
     * sirc.php); the 7 command bits then the device bits, LSB-first. */
    sirc_frame(&f, 21u | (1u << 7), 12, 1, 1);
    expect(&f, IR_PROTO_SIRC12, 0x01, 0x15);
    sirc_frame(&f, 21u | (0x1Au << 7), 15, 1, 1);
    expect(&f, IR_PROTO_SIRC15, 0x1A, 0x15);
    sirc_frame(&f, 21u | (0x0A41u << 7), 20, 1, 1);
    expect(&f, IR_PROTO_SIRC20, 0x0A41, 0x15);
}

/* ----- AC4: no other protocol, and nothing out of noise ------------------- */

static void test_one_protocol_only(void)
{
    frame_t f;
    ir_frame_t out;
    char bits[72];

    code_bits(bits, 0x20DF10EFu, 32);
    pdm_bits(&f, 9000, 4500, 562, 1687, 562, bits);
    for (int p = IR_PROTO_NEC; p < IR_PROTO_COUNT; p++)
        CHECK_INT(ir_decode_proto((ir_proto_t)p, f.w, f.n, &out) == 0,
                  p == IR_PROTO_NEC);

    code_bits(bits, 0xE0E040BFu, 32);
    pdm_bits(&f, 4500, 4500, 550, 1650, 550, bits);
    for (int p = IR_PROTO_NEC; p < IR_PROTO_COUNT; p++)
        CHECK_INT(ir_decode_proto((ir_proto_t)p, f.w, f.n, &out) == 0,
                  p == IR_PROTO_SAMSUNG32);

    /* NEC and Pioneer share a 32-bit layout: the 8.5 ms header is Pioneer's. */
    pdm_bits(&f, 8500, 4225, 500, 1500, 500,
             "10001100 01110011 00111000 11000111");
    CHECK_INT(ir_decode(f.w, f.n, &out), 0);
    CHECK_INT(out.proto, IR_PROTO_PIONEER);
    CHECK_INT(ir_decode_proto(IR_PROTO_NEC, f.w, f.n, &out), -ENOMSG);

    CHECK_INT(ir_decode_proto(IR_PROTO_UNKNOWN, f.w, f.n, &out), -EINVAL);
    CHECK_INT(ir_decode_proto(IR_PROTO_COUNT, f.w, f.n, &out), -EINVAL);
}

static void test_garbage_is_unknown(void)
{
    frame_t f;
    ir_frame_t out;
    uint32_t w[64] = { 0 };

    CHECK_INT(ir_decode(w, 0, &out), -EINVAL);

    /* Half a frame: the NEC header and a few bits, nothing more. */
    start(&f, 1, 1);
    mark(&f, 9000);
    space(&f, 4500);
    for (int i = 0; i < 6; i++) { mark(&f, 562); space(&f, 562); }
    finish(&f);
    CHECK_INT(ir_decode(f.w, f.n, &out), IR_DECODE_UNKNOWN);
    CHECK_INT(out.proto, IR_PROTO_UNKNOWN);

    /* 64 runs of pseudo-random length, from a fixed seed. */
    uint32_t x = 12345;
    for (int i = 0; i < 64; i++) {
        x = x * 1103515245u + 12345u;
        uint32_t us = 100 + (x >> 8) % 5000;
        w[i] = ((i % 2) ? LIRC_MODE2_SPACE : LIRC_MODE2_PULSE) | us;
    }
    int rc = ir_decode(w, 64, &out);
    CHECK(rc == IR_DECODE_UNKNOWN || rc < 0);
    CHECK_INT(out.proto, IR_PROTO_UNKNOWN);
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
    static const struct { ir_proto_t p; const char *name; } T[] = {
        { IR_PROTO_NEC, "NEC" },           { IR_PROTO_NEC_EXT, "NECext" },
        { IR_PROTO_NEC42, "NEC42" },       { IR_PROTO_NEC42_EXT, "NEC42ext" },
        { IR_PROTO_SAMSUNG32, "Samsung32" }, { IR_PROTO_RC5, "RC5" },
        { IR_PROTO_RC5X, "RC5X" },         { IR_PROTO_RC6, "RC6" },
        { IR_PROTO_SIRC12, "SIRC" },       { IR_PROTO_SIRC15, "SIRC15" },
        { IR_PROTO_SIRC20, "SIRC20" },     { IR_PROTO_KASEIKYO, "Kaseikyo" },
        { IR_PROTO_RCA, "RCA" },           { IR_PROTO_PIONEER, "Pioneer" },
    };
    CHECK_INT((int)(sizeof(T) / sizeof(T[0])), IR_PROTO_COUNT - 1);
    for (size_t i = 0; i < sizeof(T) / sizeof(T[0]); i++) {
        CHECK_STR(ir_proto_name(T[i].p), T[i].name);
        CHECK_INT(ir_proto_from_name(T[i].name, strlen(T[i].name)), T[i].p);
    }
    CHECK_STR(ir_proto_name(IR_PROTO_UNKNOWN), "unknown");
    CHECK_STR(ir_proto_name((ir_proto_t)99), "unknown");

    /* The aliases an earlier reader took stay. */
    CHECK_INT(ir_proto_from_name("NEC-ext", 7), IR_PROTO_NEC_EXT);
    CHECK_INT(ir_proto_from_name("RC5-X", 5), IR_PROTO_RC5X);
    CHECK_INT(ir_proto_from_name("Sony", 4), IR_PROTO_SIRC12);
    CHECK_INT(ir_proto_from_name("necext", 6), IR_PROTO_NEC_EXT);
    CHECK_INT(ir_proto_from_name("Panasonic", 9), IR_PROTO_UNKNOWN);
    /* The length counts: a prefix of a longer name is not that name. */
    CHECK_INT(ir_proto_from_name("NEC42ext", 3), IR_PROTO_NEC);
    CHECK_INT(ir_proto_from_name("NEC42ext", 5), IR_PROTO_NEC42);
    CHECK_INT(ir_proto_from_name(NULL, 3), IR_PROTO_UNKNOWN);
}

static void test_proto_constants(void)
{
    CHECK_INT(ir_proto_carrier_hz(IR_PROTO_NEC), 38000);
    CHECK_INT(ir_proto_carrier_hz(IR_PROTO_RC5), 36000);
    CHECK_INT(ir_proto_carrier_hz(IR_PROTO_RC6), 36000);
    CHECK_INT(ir_proto_carrier_hz(IR_PROTO_SIRC15), 40000);
    CHECK_INT(ir_proto_carrier_hz(IR_PROTO_PIONEER), 40000);
    CHECK_INT(ir_proto_duty_pct(IR_PROTO_NEC), 33);
    CHECK_INT(ir_proto_repeats(IR_PROTO_SIRC12), 3);
    CHECK_INT(ir_proto_repeats(IR_PROTO_SIRC20), 3);
    CHECK_INT(ir_proto_repeats(IR_PROTO_NEC), 1);
    CHECK_INT(ir_proto_repeats(IR_PROTO_RC6), 1);
    CHECK_INT(ir_proto_address_bits(IR_PROTO_KASEIKYO), 26);
    CHECK_INT(ir_proto_command_bits(IR_PROTO_NEC_EXT), 16);
    CHECK_INT(ir_proto_address_bits(IR_PROTO_UNKNOWN), 0);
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
    test_proto_constants();
    test_reference_vectors();
    test_one_protocol_only();
    test_garbage_is_unknown();
    return t_report("test_ir_decode");
}
