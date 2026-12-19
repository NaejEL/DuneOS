/*
 * SUBGHZ-04 S4 — the static-protocol decoder, compiled from the SHIPPED
 * sdk/radio/sub_proto.c. The fixtures are built here by hand from the pulse
 * shape of each protocol (not through the encoder under test): a bit is a pulse
 * and a space in the ratio 1:m, the frame ends with a one-TE pulse and a gap.
 */

#include "duneos/sub_proto.h"
#include "tassert.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *name;
    int         mult, te, gap_te;
    uint32_t    bit;
    uint64_t    key;
} fixture_t;

static const fixture_t FIX[] = {
    { "Princeton", 3, 390, 31, 24, 0xA5C3F0 },
    { "CAME",      2, 320, 36, 12, 0x5A3 },
    { "CAME",      2, 320, 36, 24, 0x123456 },
    { "Nice FLO",  2, 700, 36, 12, 0xC31 },
    { "Nice FLO",  2, 700, 36, 24, 0xABCDEF },
    { "Linear",    3, 500, 36, 10, 0x2A5 },
    { "GateTX",    2, 350, 36, 24, 0xF0F0AA },
    { "Holtek",    2, 430, 36, 12, 0x96C },
};
#define FIX_N (sizeof(FIX) / sizeof(FIX[0]))

static int jitter(int v, int pct)
{
    if (!pct) return v;
    return v + v * (rand() % (2 * pct + 1) - pct) / 100;
}

static size_t frames(const fixture_t *f, int reps, int jit_pct, int32_t *out)
{
    size_t n = 0;
    for (int r = 0; r < reps; r++) {
        for (int b = (int)f->bit - 1; b >= 0; b--) {
            int one = (int)((f->key >> b) & 1);
            int hi = one ? f->mult * f->te : f->te;
            int lo = one ? f->te : f->mult * f->te;
            out[n++] = jitter(hi, jit_pct);
            out[n++] = -jitter(lo, jit_pct);
        }
        out[n++] = jitter(f->te, jit_pct);
        out[n++] = -jitter(f->gap_te * f->te, jit_pct);
    }
    return n;
}

static size_t noise(int32_t *out, int count)
{
    size_t n = 0;
    for (int i = 0; i < count; i++) out[n++] = (i % 2 ? -1 : 1) * (60 + rand() % 3500);
    out[n++] = -20000;
    return n;
}

static void expect(const fixture_t *f, const int32_t *s, size_t n)
{
    sub_decoded_t d;
    int found = sub_proto_decode(s, n, &d);
    CHECK_INT(found, 1);
    if (!found) return;
    CHECK_STR(d.name, f->name);
    CHECK_INT((int)d.bit, (int)f->bit);
    CHECK((d.key == f->key));
    CHECK(!d.rolling);
}

static void test_each_protocol_decodes_from_three_repeated_frames(void)
{
    static int32_t s[512];
    for (size_t i = 0; i < FIX_N; i++) {
        size_t n = frames(&FIX[i], 3, 0, s);
        expect(&FIX[i], s, n);
    }
}

static void test_they_decode_with_jitter_and_noise_around(void)
{
    static int32_t s[1024];
    for (size_t i = 0; i < FIX_N; i++) {
        for (int seed = 1; seed <= 5; seed++) {
            srand((unsigned)(seed * 31 + (int)i));
            size_t n = noise(s, 200);
            n += frames(&FIX[i], 4, 20, s + n);
            n += noise(s + n, 200);
            expect(&FIX[i], s, n);
        }
    }
}

static void test_the_measured_te_is_returned(void)
{
    static int32_t s[256];
    fixture_t f = { "CAME", 2, 340, 36, 12, 0x5A3 };
    size_t n = frames(&f, 3, 0, s);
    sub_decoded_t d;
    CHECK_INT(sub_proto_decode(s, n, &d), 1);
    CHECK_INT((int)d.te, 340);
    CHECK_STR(d.name, "CAME");
}

static void test_a_single_frame_is_not_enough(void)
{
    static int32_t s[128];
    size_t n = frames(&FIX[0], 1, 0, s);
    sub_decoded_t d;
    CHECK_INT(sub_proto_decode(s, n, &d), 0);
}

static void test_two_different_frames_do_not_confirm_each_other(void)
{
    static int32_t s[256];
    fixture_t a = FIX[0], b = FIX[0];
    b.key ^= 1;
    size_t n = frames(&a, 1, 0, s);
    n += frames(&b, 1, 0, s + n);
    sub_decoded_t d;
    CHECK_INT(sub_proto_decode(s, n, &d), 0);
}

static void test_pure_noise_decodes_to_nothing(void)
{
    static int32_t s[2100];
    for (unsigned seed = 1; seed <= 20; seed++) {
        srand(seed);
        for (size_t i = 0; i < 2000; i++) s[i] = (i % 2 ? -1 : 1) * (50 + rand() % 4000);
        sub_decoded_t d;
        CHECK_INT(sub_proto_decode(s, 2000, &d), 0);
        for (size_t i = 0; i < 2000; i++) {
            int v = 50 + rand() % 4000;
            s[i] = (rand() & 1) ? v : -v;
        }
        CHECK_INT(sub_proto_decode(s, 2000, &d), 0);
    }
    CHECK_INT(sub_proto_decode(NULL, 5, NULL), 0);
}

/* 23 preamble pulses, a header gap, 66 bits: the shape sub_rolling recognises. */
static size_t keeloq_shaped(int32_t *out)
{
    const int te = 400;
    size_t n = 0;
    for (int i = 0; i < 23; i++) {
        out[n++] = te;
        out[n++] = -te;
    }
    n--;
    out[n++] = -10 * te;
    for (int i = 0; i < 66; i++) {
        int one = (int)((0x5A3C96E1A5C3F00FULL >> (i % 64)) & 1);
        int hi = one ? 2 * te : te;
        out[n++] = hi;
        out[n++] = -(3 * te - hi);
    }
    out[n - 1] = -15 * te;
    return n;
}

static void test_a_keeloq_shaped_capture_is_labelled_rolling(void)
{
    static int32_t s[512];
    size_t n = keeloq_shaped(s);
    sub_decoded_t d;
    CHECK_INT(sub_proto_decode(s, n, &d), 1);
    CHECK_STR(d.name, "KeeLoq");
    CHECK(d.rolling);
    CHECK_INT((int)d.bit, 66);
    CHECK((d.key == 0));
    CHECK(sub_proto_is_rolling(d.name));
    CHECK(!sub_proto_is_rolling("Princeton"));
}

static void test_a_key_file_round_trips_through_the_meta(void)
{
    sub_decoded_t d;
    memset(&d, 0, sizeof(d));
    strcpy(d.name, "Princeton");
    d.bit = 24;
    d.key = 0xA5C3F0;
    d.te = 390;
    sub_meta_t m;
    memset(&m, 0, sizeof(m));
    sub_proto_fill_meta(&d, &m);
    CHECK_STR(m.key, "00 00 00 00 00 A5 C3 F0");
    CHECK_INT((int)m.key_len, 8);
    uint64_t k = 0;
    CHECK_INT(sub_proto_meta_key(&m, &k), 0);
    CHECK((k == 0xA5C3F0));
    m.key_len = 0;
    CHECK(sub_proto_meta_key(&m, &k) < 0);
}

int main(void)
{
    test_each_protocol_decodes_from_three_repeated_frames();
    test_they_decode_with_jitter_and_noise_around();
    test_the_measured_te_is_returned();
    test_a_single_frame_is_not_enough();
    test_two_different_frames_do_not_confirm_each_other();
    test_pure_noise_decodes_to_nothing();
    test_a_keeloq_shaped_capture_is_labelled_rolling();
    test_a_key_file_round_trips_through_the_meta();
    return t_report("test_sub_decode");
}
