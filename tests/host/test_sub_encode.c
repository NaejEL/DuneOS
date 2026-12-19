/*
 * SUBGHZ-04 S4 — the static-protocol encoder, compiled from the SHIPPED
 * sdk/radio/sub_proto.c: an encode then a decode returns the same protocol,
 * bit count and key, and the refusals are the contract (-EPERM for KeeLoq).
 */

#include "duneos/sub_proto.h"
#include "tassert.h"

#include <errno.h>
#include <stdint.h>
#include <string.h>

typedef struct {
    const char *name;
    uint32_t    bit;
} shape_t;

static const shape_t SHAPES[] = {
    { "Princeton", 24 }, { "CAME", 12 }, { "CAME", 24 }, { "Nice FLO", 12 },
    { "Nice FLO", 24 }, { "Linear", 10 }, { "GateTX", 24 }, { "Holtek", 12 },
};
#define SHAPE_N (sizeof(SHAPES) / sizeof(SHAPES[0]))

static void test_encode_then_decode_returns_the_same_key(void)
{
    static int32_t s[SUB_PROTO_MAX_SAMPLES];
    for (size_t i = 0; i < SHAPE_N; i++) {
        uint64_t mask = (1ULL << SHAPES[i].bit) - 1;
        const uint64_t keys[] = { 0x1u & mask, 0xA5A5A5A5u & mask, mask, 0x123456u & mask };
        for (size_t k = 0; k < sizeof(keys) / sizeof(keys[0]); k++) {
            size_t n = 0;
            CHECK_INT(sub_proto_encode(SHAPES[i].name, SHAPES[i].bit, keys[k], 0,
                                       SUB_PROTO_REPEATS, s, SUB_PROTO_MAX_SAMPLES, &n), 0);
            CHECK_INT((int)n, (int)(SUB_PROTO_REPEATS * (2 * SHAPES[i].bit + 2)));
            CHECK(s[0] > 0);
            CHECK(s[n - 1] < 0);
            sub_decoded_t d;
            CHECK_INT(sub_proto_decode(s, n, &d), 1);
            CHECK_STR(d.name, SHAPES[i].name);
            CHECK_INT((int)d.bit, (int)SHAPES[i].bit);
            CHECK((d.key == keys[k]));
            CHECK_INT((int)d.te, (int)sub_proto_nominal_te(SHAPES[i].name, SHAPES[i].bit));
        }
    }
}

static void test_a_given_te_is_used_and_read_back(void)
{
    static int32_t s[SUB_PROTO_MAX_SAMPLES];
    size_t n = 0;
    CHECK_INT(sub_proto_encode("princeton", 24, 0xABCDEF, 410, 3, s, SUB_PROTO_MAX_SAMPLES, &n), 0);
    CHECK_INT(s[0] == 410 || s[0] == 1230, 1);
    sub_decoded_t d;
    CHECK_INT(sub_proto_decode(s, n, &d), 1);
    CHECK_INT((int)d.te, 410);
}

static void test_errors(void)
{
    int32_t s[SUB_PROTO_MAX_SAMPLES];
    size_t n = 0;
    CHECK_INT(sub_proto_encode("KeeLoq", 66, 0, 0, 1, s, SUB_PROTO_MAX_SAMPLES, &n), -EPERM);
    CHECK_INT(sub_proto_encode("keeloq", 66, 0, 0, 1, s, SUB_PROTO_MAX_SAMPLES, &n), -EPERM);
    CHECK_INT(sub_proto_encode("Nope", 12, 0, 0, 1, s, SUB_PROTO_MAX_SAMPLES, &n), -ENOTSUP);
    CHECK_INT(sub_proto_encode("CAME", 13, 0, 0, 1, s, SUB_PROTO_MAX_SAMPLES, &n), -EINVAL);
    CHECK_INT(sub_proto_encode("CAME", 12, 0x1000, 0, 1, s, SUB_PROTO_MAX_SAMPLES, &n), -EINVAL);
    CHECK_INT(sub_proto_encode("CAME", 12, 1, 50, 1, s, SUB_PROTO_MAX_SAMPLES, &n), -EINVAL);
    CHECK_INT(sub_proto_encode("CAME", 12, 1, 0, 0, s, SUB_PROTO_MAX_SAMPLES, &n), -EINVAL);
    CHECK_INT(sub_proto_encode("CAME", 12, 1, 0, 5, s, 10, &n), -ENOSPC);
    CHECK_INT(sub_proto_encode(NULL, 12, 1, 0, 1, s, SUB_PROTO_MAX_SAMPLES, &n), -ENOTSUP);
}

static void test_the_protocol_list_for_add_manually(void)
{
    CHECK_INT((int)sub_proto_count(), 6);
    uint8_t bits[4];
    for (size_t i = 0; i < sub_proto_count(); i++) {
        const char *name = sub_proto_name(i);
        CHECK(name != NULL);
        int nb = sub_proto_bits(name, bits, sizeof(bits));
        CHECK(nb >= 1);
        for (int k = 0; k < nb; k++) CHECK(sub_proto_nominal_te(name, bits[k]) > 0);
    }
    CHECK(sub_proto_name(sub_proto_count()) == NULL);
    CHECK_INT(sub_proto_bits("KeeLoq", bits, sizeof(bits)), -EPERM);
    CHECK_INT(sub_proto_bits("Nope", bits, sizeof(bits)), -ENOTSUP);
    CHECK_INT((int)sub_proto_nominal_te("CAME", 13), 0);
}

int main(void)
{
    test_encode_then_decode_returns_the_same_key();
    test_a_given_te_is_used_and_read_back();
    test_errors();
    test_the_protocol_list_for_add_manually();
    return t_report("test_sub_encode");
}
