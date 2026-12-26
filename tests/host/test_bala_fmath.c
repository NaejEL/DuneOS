#include <math.h>
#include <stdio.h>

#include "bala_fmath.h"
#include "tassert.h"

static void test_sqrt_matches_libm_over_the_working_range(void)
{
    float worst = 0.0f;
    for (float x = 1e-4f; x < 1e5f; x *= 1.07f) {
        float r = fabsf(bala_sqrtf(x) / sqrtf(x) - 1.0f);
        if (r > worst) worst = r;
    }
    CHECK(worst < 3e-7f);
    CHECK(bala_sqrtf(0.0f) == 0.0f);
    CHECK(bala_sqrtf(-4.0f) == 0.0f);
    CHECK(bala_sqrtf(4.0f) == 2.0f);
}

static void test_sin_and_cos_match_libm_over_several_turns(void)
{
    float ws = 0.0f, wc = 0.0f;
    for (float x = -13.0f; x <= 13.0f; x += 0.00371f) {
        float es = fabsf(bala_sinf(x) - sinf(x)), ec = fabsf(bala_cosf(x) - cosf(x));
        if (es > ws) ws = es;
        if (ec > wc) wc = ec;
    }
    CHECK(ws < 2e-6f);
    CHECK(wc < 2e-6f);
    CHECK(fabsf(bala_sinf(0.0f)) < 1e-9f);
    CHECK(fabsf(bala_cosf(0.0f) - 1.0f) < 1e-9f);
    CHECK(bala_sinf(1e9f) == 0.0f);
}

static void test_atan2_matches_libm_in_every_quadrant(void)
{
    float worst = 0.0f;
    for (int i = 0; i < 720; i++) {
        float a = ((float)i + 0.37f) * 3.14159265f / 360.0f;
        for (float r = 0.01f; r < 30.0f; r *= 3.1f) {
            float y = r * sinf(a), x = r * cosf(a);
            float e = fabsf(bala_atan2f(y, x) - atan2f(y, x));
            if (e > worst) worst = e;
        }
    }
    CHECK(worst < 2e-6f);
    CHECK(bala_atan2f(0.0f, 0.0f) == 0.0f);
    CHECK(fabsf(bala_atan2f(1.0f, 0.0f) - 1.57079633f) < 1e-6f);
    CHECK(fabsf(bala_atan2f(-1.0f, 0.0f) + 1.57079633f) < 1e-6f);
    CHECK(fabsf(bala_atan2f(0.0f, -1.0f) - 3.14159265f) < 1e-6f);
}

int main(void)
{
    test_sqrt_matches_libm_over_the_working_range();
    test_sin_and_cos_match_libm_over_several_turns();
    test_atan2_matches_libm_in_every_quadrant();
    return t_report("test_bala_fmath");
}
