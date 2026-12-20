/* LED-01 AC6: wire order, board brightness, current budget and write lengths. */
#include "tassert.h"
#include "duneos/ledstrip_core.h"

#include <errno.h>
#include <string.h>

static void test_wire_order(void)
{
    static const struct { ledstrip_order_t o; uint8_t want[3]; } rows[] = {
        { LEDSTRIP_ORDER_GRB, { 20, 10, 30 } }, { LEDSTRIP_ORDER_RGB, { 10, 20, 30 } },
        { LEDSTRIP_ORDER_BRG, { 30, 10, 20 } }, { LEDSTRIP_ORDER_RBG, { 10, 30, 20 } },
        { LEDSTRIP_ORDER_GBR, { 20, 30, 10 } }, { LEDSTRIP_ORDER_BGR, { 30, 20, 10 } },
    };
    const uint8_t rgb[3] = { 10, 20, 30 };
    for (size_t i = 0; i < 6; i++) {
        uint8_t out[3];
        ledstrip_permute(rows[i].o, rgb, out);
        CHECK(memcmp(out, rows[i].want, 3) == 0);
    }
    /* every order is a permutation: three distinct inputs come out distinct */
    for (int o = 0; o < 6; o++) {
        uint8_t out[3];
        ledstrip_permute((ledstrip_order_t)o, rgb, out);
        CHECK(out[0] != out[1] && out[1] != out[2] && out[0] != out[2]);
    }
}

static void test_scale_all_pairs(void)
{
    for (unsigned x = 0; x < 256; x++)
        for (unsigned s = 0; s < 256; s++)
            if (ledstrip_scale8((uint8_t)x, (uint8_t)s) != ((x * (s + 1u)) >> 8)) CHECK(0);
    for (unsigned x = 0; x < 256; x++) CHECK_INT(ledstrip_scale8((uint8_t)x, 255), x);
    CHECK(1);
}

static void white(uint8_t *buf, size_t n, uint8_t v)
{
    memset(buf, v, 3 * n);
}

static void test_estimate(void)
{
    uint8_t buf[24];
    white(buf, 8, 255);
    CHECK_INT(ledstrip_estimate_ma(buf, 8), 344);
    white(buf, 8, 0);
    CHECK_INT(ledstrip_estimate_ma(buf, 8), 8);
}

static void test_cap_over_budget(void)
{
    uint8_t buf[24];
    uint8_t scale = 255;
    white(buf, 8, 255);
    uint32_t est = ledstrip_cap_frame(buf, 8, 200, &scale);
    CHECK(est >= 190 && est <= 200);
    CHECK(scale < 255);
    CHECK_INT(ledstrip_estimate_ma(buf, 8), est);
    for (int i = 1; i < 24; i++) CHECK(buf[i] == buf[0]);
}

static void test_cap_under_budget_is_identity(void)
{
    uint8_t buf[24], ref[24];
    for (int i = 0; i < 24; i++) buf[i] = ref[i] = (uint8_t)(i * 3);
    uint8_t scale = 0;
    uint32_t est = ledstrip_cap_frame(buf, 8, 344, &scale);
    CHECK(memcmp(buf, ref, 24) == 0);
    CHECK_INT(scale, 255);
    CHECK_INT(est, ledstrip_estimate_ma(ref, 8));
}

static void test_cap_never_exceeds_and_ends(void)
{
    for (uint32_t max_ma = 1; max_ma < 400; max_ma += 7) {
        uint8_t buf[24];
        white(buf, 8, 255);
        uint8_t scale;
        uint32_t est = ledstrip_cap_frame(buf, 8, max_ma, &scale);
        /* below the idle current nothing fits: the frame goes black */
        if (max_ma >= 8) CHECK(est <= max_ma);
        else CHECK_INT(scale, 0);
    }
}

static void test_write_lengths(void)
{
    CHECK_INT(ledstrip_write_pixels(0, 8), -EINVAL);
    CHECK_INT(ledstrip_write_pixels(1, 8), -EINVAL);
    CHECK_INT(ledstrip_write_pixels(4, 8), -EINVAL);
    CHECK_INT(ledstrip_write_pixels(23, 8), -EINVAL);
    CHECK_INT(ledstrip_write_pixels(24, 8), 8);
    CHECK_INT(ledstrip_write_pixels(300, 8), 8);
    CHECK_INT(ledstrip_write_pixels(3, 8), 1);
    CHECK_INT(ledstrip_write_pixels(9, 8), 3);
}

int main(void)
{
    test_wire_order();
    test_scale_all_pairs();
    test_estimate();
    test_cap_over_budget();
    test_cap_under_budget_is_identity();
    test_cap_never_exceeds_and_ends();
    test_write_lengths();
    return t_report("test_ledstrip_frame");
}
