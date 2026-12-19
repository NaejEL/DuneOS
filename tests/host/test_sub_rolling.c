/*
 * SUBGHZ-04 — the KeeLoq-shaped frame recogniser, compiled from the SHIPPED
 * sdk/radio/sub_rolling.c. Recognition only: it labels, never decodes.
 */

#include "duneos/sub_rolling.h"
#include "tassert.h"

#include <stdint.h>
#include <stdlib.h>

#define TE 400

/* 23 preamble pulses, a 10 TE header gap, 66 PWM bits (1/3 or 2/3 TE high). */
static size_t keeloq_frame(int32_t *out, uint64_t bits, int jitter_pct, unsigned seed)
{
    srand(seed);
    size_t n = 0;
    for (int i = 0; i < 23; i++) {
        out[n++] = TE;
        out[n++] = -TE;
    }
    n--;
    out[n++] = -10 * TE;
    for (int i = 0; i < 66; i++) {
        int one = (int)((bits >> (i % 64)) & 1);
        int hi = one ? 2 * TE : TE, lo = 3 * TE - hi;
        if (jitter_pct) {
            hi += hi * (rand() % (2 * jitter_pct + 1) - jitter_pct) / 100;
            lo += lo * (rand() % (2 * jitter_pct + 1) - jitter_pct) / 100;
        }
        out[n++] = hi;
        out[n++] = -lo;
    }
    out[n - 1] = -(15 * TE);
    return n;
}

static void test_a_keeloq_shaped_frame_is_recognised(void)
{
    static int32_t s[512];
    size_t n = keeloq_frame(s, 0x5A3C96E1A5C3F00FULL, 0, 1);
    CHECK(sub_is_rolling_code(s, n));
    n = keeloq_frame(s, 0xFFFFFFFFFFFFFFFFULL, 0, 1);
    CHECK(sub_is_rolling_code(s, n));
}

static void test_it_holds_with_jitter_and_noise_around(void)
{
    static int32_t s[1024];
    size_t n = 0;
    srand(7);
    for (int i = 0; i < 200; i++) s[n++] = (i % 2 ? -1 : 1) * (50 + rand() % 3000);
    n += keeloq_frame(s + n, 0x123456789ABCDEF0ULL, 15, 3);
    for (int i = 0; i < 200; i++) s[n++] = (i % 2 ? -1 : 1) * (50 + rand() % 3000);
    CHECK(sub_is_rolling_code(s, n));
}

static void test_noise_and_a_static_frame_are_not_rolling(void)
{
    static int32_t s[4096];
    srand(11);
    for (size_t i = 0; i < 2000; i++) s[i] = (i % 2 ? -1 : 1) * (50 + rand() % 3000);
    CHECK(!sub_is_rolling_code(s, 2000));

    /* A Princeton-like static frame: sync gap then 24 PWM bits, no preamble. */
    size_t n = 0;
    for (int rep = 0; rep < 4; rep++) {
        for (int i = 0; i < 24; i++) {
            int one = (0xA5C3F0 >> i) & 1;
            s[n++] = one ? 1050 : 350;
            s[n++] = one ? -350 : -1050;
        }
        s[n++] = 350;
        s[n++] = -10850;
    }
    CHECK(!sub_is_rolling_code(s, n));
    CHECK(!sub_is_rolling_code(NULL, 5));
    CHECK(!sub_is_rolling_code(s, 0));
}

int main(void)
{
    test_a_keeloq_shaped_frame_is_recognised();
    test_it_holds_with_jitter_and_noise_around();
    test_noise_and_a_static_frame_are_not_rolling();
    return t_report("test_sub_rolling");
}
