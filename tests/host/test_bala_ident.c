/*
 * test_bala_ident.c — swing and fall to pendulum length (apps/user/bala/bala_ident.c).
 * Known answers: g = 9.80665; a 0.5 m pendulum swings with T = 2 pi sqrt(0.5 / g)
 * = 1.41873 s; a fall with lambda = sqrt(g / 0.06) = 12.7843 1/s.
 */
#include "bala_ident.h"
#include "tassert.h"

#include <errno.h>
#include <math.h>

static int near(float a, float b, float tol)
{
    return fabsf(a - b) <= tol;
}

static void test_swing_known_answers(void)
{
    float l = 0;
    CHECK_INT(bala_ident_from_swing(1.41873f, &l), 0);
    CHECK(near(l, 0.5f, 1e-3f));
    CHECK_INT(bala_ident_from_swing(0.7f, &l), 0);
    CHECK(near(l, 9.80665f * 0.7f * 0.7f / (4.0f * 3.14159265f * 3.14159265f), 1e-4f));
}

static void test_growth_known_answers(void)
{
    float l = 0;
    CHECK_INT(bala_ident_from_growth(12.7843f, &l), 0);
    CHECK(near(l, 0.06f, 1e-4f));
}

static void test_out_of_bounds_refused_and_untouched(void)
{
    float l = 7.0f;
    CHECK_INT(bala_ident_from_swing(0.0f, &l), -EINVAL);
    CHECK_INT(bala_ident_from_swing(-1.0f, &l), -EINVAL);
    CHECK_INT(bala_ident_from_swing(0.1f, &l), -EINVAL);
    CHECK_INT(bala_ident_from_swing(5.0f, &l), -EINVAL);
    CHECK_INT(bala_ident_from_growth(0.0f, &l), -EINVAL);
    CHECK_INT(bala_ident_from_growth(100.0f, &l), -EINVAL);
    CHECK_INT(bala_ident_from_growth(1.0f, &l), -EINVAL);
    CHECK(l == 7.0f);
}

static void test_growth_rate_fit(void)
{
    float th[300];
    for (int i = 0; i < 300; i++) th[i] = 0.003f * expf(12.7843f * 0.005f * (float)i);
    float lam = 0;
    CHECK_INT(bala_ident_growth_rate(th, 300, 0.005f, 0.01f, 0.5f, &lam), 0);
    CHECK(near(lam, 12.7843f, 0.05f));
    float l = 0;
    CHECK_INT(bala_ident_from_growth(lam, &l), 0);
    CHECK(near(l, 0.06f, 1e-3f));
}

static void test_growth_rate_ignores_the_sign_and_the_window(void)
{
    float th[200];
    for (int i = 0; i < 200; i++) th[i] = -0.01f * expf(8.0f * 0.01f * (float)i);
    float lam = 0;
    CHECK_INT(bala_ident_growth_rate(th, 200, 0.01f, 0.02f, 0.3f, &lam), 0);
    CHECK(near(lam, 8.0f, 0.05f));
}

static void test_growth_rate_errors(void)
{
    float th[10] = { 0.1f, 0.1f, 0.1f, 0.1f, 0.1f, 0.1f, 0.1f, 0.1f, 0.1f, 0.1f };
    float lam = 3.0f;
    CHECK_INT(bala_ident_growth_rate(th, 10, 0.01f, 0.01f, 0.5f, &lam), -ERANGE);
    CHECK_INT(bala_ident_growth_rate(th, 4, 0.01f, 0.01f, 0.5f, &lam), -ENODATA);
    CHECK_INT(bala_ident_growth_rate(th, 10, 0.01f, 0.5f, 0.6f, &lam), -ENODATA);
    CHECK_INT(bala_ident_growth_rate(th, 10, 0.0f, 0.01f, 0.5f, &lam), -EINVAL);
    CHECK_INT(bala_ident_growth_rate(th, 10, 0.01f, 0.5f, 0.1f, &lam), -EINVAL);
    CHECK_INT(bala_ident_growth_rate(th, 10, 0.01f, 0.0f, 0.5f, &lam), -EINVAL);
    CHECK(lam == 3.0f);
}

static void test_decaying_series_is_not_a_fall(void)
{
    float th[100];
    for (int i = 0; i < 100; i++) th[i] = 0.4f * expf(-3.0f * 0.01f * (float)i);
    float lam = 1.0f;
    CHECK_INT(bala_ident_growth_rate(th, 100, 0.01f, 0.01f, 0.5f, &lam), -ERANGE);
}

static void test_apply_length_changes_the_gains(void)
{
    bala_model_t m = bala_model_default();
    bala_weights_t w = bala_weights_default();
    float k0[BALA_NX], k1[BALA_NX];
    CHECK_INT(bala_model_gains(&m, &w, 0.01f, k0), 0);
    bala_ident_apply_length(&m, 0.12f);
    CHECK_INT(bala_model_gains(&m, &w, 0.01f, k1), 0);
    CHECK(fabsf(k1[2] - k0[2]) > 1e-3f);
}

static float l_equivalent(const bala_model_t *m)
{
    return (m->i_body + m->m_body * m->l_com * m->l_com) / (m->m_body * m->l_com);
}

static void test_apply_length_keeps_the_model_consistent(void)
{
    /* The default body (bala_model.c): l = 0.031, I = 0.00012336, m = 0.129167, so k^2 = I / m = 0.00095504 and
     * l_eq = l + k^2 / l = 0.061808, which is the 2 k = 0.061808 where the two roots of l^2 - l_eq l + k^2 = 0 meet:
     * applying that returns the same body to the tolerance a double root allows. */
    bala_model_t m = bala_model_default();
    float l_eq0 = l_equivalent(&m);
    bala_ident_apply_length(&m, l_eq0);
    CHECK(near(m.l_com, 0.031f, 3e-4f));
    CHECK(near(m.i_body, 0.00012336f, 3e-6f));

    /* Another length: the measured relation holds exactly, and the inertia stays positive. */
    m = bala_model_default();
    bala_ident_apply_length(&m, 0.09f);
    CHECK(near(l_equivalent(&m), 0.09f, 1e-5f));
    CHECK(m.l_com > 0.031f && m.l_com < 0.09f);
    CHECK(m.i_body > 0.0f);

    /* Below 2 k = 0.0618 no body with that radius of gyration swings so fast: l = l_eq / 2, and the
     * inertia is m (l_eq / 2)^2 = 0.129167 * 0.02^2 = 0.0000516667. */
    m = bala_model_default();
    bala_ident_apply_length(&m, 0.04f);
    CHECK(near(m.l_com, 0.02f, 1e-6f));
    CHECK(near(m.i_body, 0.0000516667f, 1e-8f));
    CHECK(near(l_equivalent(&m), 0.04f, 1e-5f));
}

int main(void)
{
    test_swing_known_answers();
    test_growth_known_answers();
    test_out_of_bounds_refused_and_untouched();
    test_growth_rate_fit();
    test_growth_rate_ignores_the_sign_and_the_window();
    test_growth_rate_errors();
    test_decaying_series_is_not_a_fall();
    test_apply_length_changes_the_gains();
    test_apply_length_keeps_the_model_consistent();
    return t_report("test_bala_ident");
}
