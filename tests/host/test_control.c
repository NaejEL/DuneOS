/* libcontrol known answers. Every expected value is derived in the comment above it. */

#include "duneos/control.h"
#include "tassert.h"

#include <math.h>
#include <stdint.h>

static uint32_t s_seed = 12345u;

static float urand(void)
{
    s_seed = s_seed * 1664525u + 1013904223u;
    return (float)(s_seed >> 8) / 16777216.0f;
}

/* Irwin-Hall: the sum of 12 uniforms minus 6 has mean 0 and variance 1. */
static float grand(void)
{
    float s = 0.0f;
    for (int i = 0; i < 12; i++) s += urand();
    return s - 6.0f;
}

static void test_lpf(void)
{
    /* y0 = 0 and a unit step: y_n = 1 - (1 - alpha)^n. */
    ctl_lpf_t f;
    ctl_lpf_init(&f, 10.0f, 0.01f);
    float alpha = 0.01f / (0.01f + 1.0f / (6.2831853f * 10.0f));
    CHECK(fabsf(f.alpha - alpha) < 1e-6f);
    for (int n = 1; n <= 50; n++) {
        float y = ctl_lpf_step(&f, 1.0f);
        float want = 1.0f - powf(1.0f - alpha, (float)n);
        CHECK(fabsf(y - want) < 1e-5f);
    }
    ctl_lpf_reset(&f, 3.0f);
    CHECK(f.y == 3.0f);
}

static void test_slew(void)
{
    /* rate 2.5 /s at dt 0.01 s moves 0.025 per step: a change of 1.0 takes
     * ceil(1.0 / 0.025) = 40 steps, one of 0.9 takes ceil(36) = 36. */
    ctl_slew_t s;
    ctl_slew_init(&s, 2.5f, 0.0f);
    int steps = 0;
    float prev = 0.0f;
    while (s.y != 1.0f && steps < 100) {
        float y = ctl_slew_step(&s, 1.0f, 0.01f);
        CHECK(y <= 1.0f);
        CHECK(y >= prev);
        prev = y;
        steps++;
    }
    CHECK_INT(steps, 40);
    ctl_slew_reset(&s, 1.0f);
    steps = 0;
    while (s.y != 0.1f && steps < 100) { ctl_slew_step(&s, 0.1f, 0.01f); steps++; }
    CHECK_INT(steps, 36);
    CHECK(ctl_slew_step(&s, 0.1f, 0.01f) == 0.1f);
}

static void test_pid_terms(void)
{
    /* kp 2, ki 3, kd 0.5; setpoint 1, measurement 0.4 held: e = 0.6.
     * P = 1.2. I after one step of dt 0.1 = 3 * 0.6 * 0.1 = 0.18, used in the same
     * step. D = 0 (no previous measurement, then a constant one). u = 1.38. */
    ctl_pid_t p;
    ctl_pid_init(&p, 2.0f, 3.0f, 0.5f, -10.0f, 10.0f, 0.0f);
    float u = ctl_pid_step(&p, 1.0f, 0.4f, 0.1f);
    CHECK(fabsf(u - 1.38f) < 1e-4f);
    /* Second step: I = 0.36, u = 1.2 + 0.36 = 1.56. */
    u = ctl_pid_step(&p, 1.0f, 0.4f, 0.1f);
    CHECK(fabsf(u - 1.56f) < 1e-4f);
    /* The measurement now rises by 0.1 in 0.1 s: slope 1, D = -kd * 1 = -0.5.
     * e = 0.5, P = 1.0, I = 0.36 + 3 * 0.5 * 0.1 = 0.51: u = 1.0 + 0.51 - 0.5. */
    u = ctl_pid_step(&p, 1.0f, 0.5f, 0.1f);
    CHECK(fabsf(u - 1.01f) < 1e-4f);
}

static void test_pid_no_kick(void)
{
    /* kd only: a setpoint step with a constant measurement changes nothing. */
    ctl_pid_t p;
    ctl_pid_init(&p, 0.0f, 0.0f, 4.0f, -10.0f, 10.0f, 0.0f);
    ctl_pid_step(&p, 0.0f, 1.0f, 0.01f);
    float u = ctl_pid_step(&p, 5.0f, 1.0f, 0.01f);
    CHECK(fabsf(u) < 1e-6f);
}

static void test_pid_antiwindup(void)
{
    /* kp 1, ki 10, limits +-1, error 0.5: P = 0.5 and the integral would pass the
     * limit within 5 steps of 0.01 s. Conditional integration stops it as soon as
     * the output is at the limit, so the integral stays below 0.5 + one step. */
    ctl_pid_t p;
    ctl_pid_init(&p, 1.0f, 10.0f, 0.0f, -1.0f, 1.0f, 0.0f);
    float peak = 0.0f;
    for (int i = 0; i < 100; i++) {
        ctl_pid_step(&p, 0.5f, 0.0f, 0.01f);
        if (p.integ > peak) peak = p.integ;
    }
    CHECK(peak < 0.5f + 10.0f * 0.5f * 0.01f + 1e-4f);
    float grown = p.integ;
    for (int i = 0; i < 100; i++) ctl_pid_step(&p, 0.5f, 0.0f, 0.01f);
    CHECK(fabsf(p.integ - grown) < 1e-6f);
    /* The error reverses to -0.5: u = -0.5 + integ (about 0.5) leaves the limit at
     * once, so by the second step it is below +1. */
    ctl_pid_step(&p, -0.5f, 0.0f, 0.01f);
    float u = ctl_pid_step(&p, -0.5f, 0.0f, 0.01f);
    CHECK(u < 0.99f);
}

static void test_pi(void)
{
    /* kp 1, ki 2, limit 0.5, err 1: P alone is past the limit, so nothing is
     * integrated over 100 steps; err -1 then gives -1 + 0 clamped to -0.5. */
    ctl_pi_t p;
    ctl_pi_init(&p, 1.0f, 2.0f, 0.5f);
    for (int i = 0; i < 100; i++) CHECK(ctl_pi_step(&p, 1.0f, 0.01f) == 0.5f);
    CHECK(p.integ == 0.0f);
    CHECK(ctl_pi_step(&p, -1.0f, 0.01f) == -0.5f);
    /* err 0.2, ki 2, dt 0.1: integ 0.04, u = 0.2 + 0.04. */
    ctl_pi_init(&p, 1.0f, 2.0f, 0.5f);
    CHECK(fabsf(ctl_pi_step(&p, 0.2f, 0.1f) - 0.24f) < 1e-6f);
}

static void test_complementary(void)
{
    /* Constant accelerometer angle 10 and zero rate: the angle goes to 10 (unit DC
     * gain) whatever it started from. */
    ctl_comp_t c;
    ctl_comp_init(&c, 0.5f);
    ctl_comp_step(&c, 0.0f, 0.0f, 0.01f);
    for (int i = 0; i < 2000; i++) ctl_comp_step(&c, 10.0f, 0.0f, 0.01f);
    CHECK(fabsf(c.angle - 10.0f) < 1e-3f);
    /* A ramp of 20 deg/s seen by both sensors: the filter follows it with the
     * lag of a first-order filter on the accelerometer path only, so the angle is
     * 20 t within the gyro-path error of the one-step lag. */
    ctl_comp_reset(&c, 0.0f);
    float truth = 0.0f;
    for (int i = 0; i < 300; i++) {
        truth += 20.0f * 0.01f;
        ctl_comp_step(&c, truth, 20.0f, 0.01f);
    }
    CHECK(fabsf(c.angle - truth) < 0.05f);
}

static void test_kalman(void)
{
    /* Constant angle 10 deg, gyro reads 2 deg/s of bias plus 0.2 deg/s noise, the
     * accelerometer 1.0 deg of noise, 100 Hz. After 10 s the bias is within 0.1
     * deg/s and over the last 5 s the angle error is below 0.2 deg RMS. */
    ctl_kalman_t k;
    ctl_kalman_init(&k, 0.001f, 0.003f, 1.0f);
    ctl_kalman_reset(&k, 0.0f, 0.0f);
    float sq = 0.0f;
    int n = 0;
    for (int i = 0; i < 1500; i++) {
        float gyro = 2.0f + 0.2f * grand();
        float acc = 10.0f + 1.0f * grand();
        ctl_kalman_step(&k, gyro, acc, 0.01f, 1.0f);
        if (i == 999) CHECK(fabsf(k.bias - 2.0f) < 0.1f);
        if (i >= 1000) { float e = k.angle - 10.0f; sq += e * e; n++; }
    }
    float rms = sqrtf(sq / (float)n);
    fprintf(stderr, "  kalman: bias %.3f, rms %.3f deg\n", k.bias, rms);
    CHECK(rms < 0.2f);
    /* Gated off, the angle integrates the bias-corrected gyro: the rate is gyro -
     * bias, so a gyro of bias + 5 for 1 s moves it by 5. */
    float a0 = k.angle, b = k.bias;
    for (int i = 0; i < 100; i++) ctl_kalman_step(&k, b + 5.0f, 123.0f, 0.01f, 0.0f);
    CHECK(fabsf((k.angle - a0) - 5.0f) < 1e-3f);
    CHECK(k.bias == b);
    CHECK(ctl_kalman_rate(&k, b + 3.0f) == 3.0f);
}

static void test_deadzone(void)
{
    ctl_deadzone_t d = { .dz = 0.3f, .w = 0.1f };
    /* Slopes: dz / w = 3 on the first segment, (1 - 0.3) / 0.9 = 0.7778 on the
     * second; the constant is the larger one. */
    CHECK(fabsf(ctl_deadzone_lipschitz(&d) - 3.0f) < 1e-5f);
    CHECK(ctl_deadzone_comp(&d, 0.0f) == 0.0f);
    CHECK(fabsf(ctl_deadzone_comp(&d, 1.0f) - 1.0f) < 1e-6f);
    CHECK(fabsf(ctl_deadzone_comp(&d, -1.0f) + 1.0f) < 1e-6f);
    CHECK(fabsf(ctl_deadzone_comp(&d, 0.1f) - 0.3f) < 1e-6f);
    float prev = -1.0f, L = ctl_deadzone_lipschitz(&d);
    for (int i = -1000; i <= 1000; i++) {
        float u = (float)i / 1000.0f;
        float f = ctl_deadzone_comp(&d, u);
        CHECK(f >= prev - 1e-7f);
        CHECK(fabsf(f + ctl_deadzone_comp(&d, -u)) < 1e-6f);
        if (i > -1000) CHECK(fabsf(f - prev) <= L * 0.001f + 1e-6f);
        prev = f;
    }
}

static void test_deadzone_knee(void)
{
    /* dz = 0.4 at |u| = w = 0.05, fading to the exact inverse of dz_far = 0.1 at knee = 0.45:
     * at the knee 0.1 + 0.9 * 0.45 = 0.505. Segment slope (0.505 - 0.4) / 0.4 = 0.2625;
     * first segment 0.4 / 0.05 = 8; last 0.9. The constant is 8. */
    ctl_deadzone_t d = { .dz = 0.4f, .w = 0.05f, .knee = 0.45f, .dz_far = 0.1f };
    CHECK(fabsf(ctl_deadzone_lipschitz(&d) - 8.0f) < 1e-5f);
    CHECK(ctl_deadzone_comp(&d, 0.0f) == 0.0f);
    CHECK(fabsf(ctl_deadzone_comp(&d, 0.05f) - 0.4f) < 1e-6f);
    CHECK(fabsf(ctl_deadzone_comp(&d, 0.25f) - (0.4f + 0.2f * 0.2625f)) < 1e-6f);
    CHECK(fabsf(ctl_deadzone_comp(&d, 0.45f) - 0.505f) < 1e-6f);
    CHECK(fabsf(ctl_deadzone_comp(&d, 0.7f) - (0.1f + 0.9f * 0.7f)) < 1e-6f);
    CHECK(fabsf(ctl_deadzone_comp(&d, 1.0f) - 1.0f) < 1e-6f);
    CHECK(fabsf(ctl_deadzone_comp(&d, -1.0f) + 1.0f) < 1e-6f);
    float prev = -1.0f, L = ctl_deadzone_lipschitz(&d);
    for (int i = -1000; i <= 1000; i++) {
        float u = (float)i / 1000.0f;
        float f = ctl_deadzone_comp(&d, u);
        CHECK(f >= prev - 1e-7f);
        CHECK(fabsf(f + ctl_deadzone_comp(&d, -u)) < 1e-6f);
        if (i > -1000) CHECK(fabsf(f - prev) <= L * 0.001f + 1e-6f);
        prev = f;
    }
    /* A peak above the value the far curve reaches at the knee is lowered to it: the lift never falls. */
    ctl_deadzone_t hi = { .dz = 0.9f, .w = 0.05f, .knee = 0.2f, .dz_far = 0.1f };
    CHECK(fabsf(ctl_deadzone_comp(&hi, 0.05f) - 0.28f) < 1e-6f);
    CHECK(fabsf(ctl_deadzone_comp(&hi, 0.2f) - 0.28f) < 1e-6f);
}

static void test_sfb(void)
{
    /* -K.(x - xref) = -(1*(3-1) + 2*(2-0) + 3*(-1-1) + 4*(0-0.5)) = -(2 + 4 - 6 - 2) = 2 */
    float K[4] = { 1, 2, 3, 4 }, x[4] = { 3, 2, -1, 0 }, r[4] = { 1, 0, 1, 0.5f };
    CHECK(fabsf(ctl_sfb(K, x, r, 4) - 2.0f) < 1e-6f);
    CHECK(ctl_sfb(K, x, r, 7) == 0.0f);
}

static void test_c2d(void)
{
    /* Double integrator: Ad = [1 dt; 0 1], Bd = [dt^2/2; dt]. */
    float A[4] = { 0, 1, 0, 0 }, B[2] = { 0, 1 }, Ad[4], Bd[2];
    CHECK_INT(ctl_c2d(A, B, 2, 0.1f, Ad, Bd), 0);
    CHECK(fabsf(Ad[0] - 1.0f) < 1e-6f && fabsf(Ad[1] - 0.1f) < 1e-6f);
    CHECK(fabsf(Ad[2]) < 1e-6f && fabsf(Ad[3] - 1.0f) < 1e-6f);
    CHECK(fabsf(Bd[0] - 0.005f) < 1e-6f && fabsf(Bd[1] - 0.1f) < 1e-6f);
    /* Scalar x' = -2 x + u over 0.3 s: Ad = e^-0.6, Bd = (1 - e^-0.6) / 2. */
    float a = -2.0f, b = 1.0f, ad, bd;
    CHECK_INT(ctl_c2d(&a, &b, 1, 0.3f, &ad, &bd), 0);
    CHECK(fabsf(ad - expf(-0.6f)) < 1e-5f);
    CHECK(fabsf(bd - (1.0f - expf(-0.6f)) / 2.0f) < 1e-5f);
    CHECK_INT(ctl_c2d(A, B, 9, 0.1f, Ad, Bd), -22);
}

static void test_lqr_scalar(void)
{
    /* x+ = a x + u, q = r = 1: p solves p^2 + (r - q - a^2 r) p - q r = 0, so
     * p = (a^2 + q - r + sqrt((a^2 + q - r)^2 + 4 q r)) / 2 with a = 1.1 gives
     * p = 1.77377 and K = a p / (r + p) = 0.70344. */
    float a = 1.1f, b = 1.0f, q = 1.0f, K = 0.0f;
    int it = 0;
    CHECK_INT(ctl_lqr_dare(&a, &b, &q, 1.0f, 1, &K, 5000, 1e-7f, &it), 0);
    float c = a * a + q - 1.0f;
    float p = (c + sqrtf(c * c + 4.0f)) / 2.0f;
    float want = a * p / (1.0f + p);
    CHECK(fabsf(K - want) < 1e-4f);
    CHECK(fabsf(K - 0.70344f) < 1e-4f);
    CHECK(it > 1);
    CHECK_INT(ctl_lqr_dare(&a, &b, &q, 0.0f, 1, &K, 10, 1e-6f, NULL), -22);
    CHECK_INT(ctl_lqr_dare(&a, &b, &q, 1.0f, 1, &K, 2, 1e-12f, NULL), -33);
}

static void test_lqr_double_integrator(void)
{
    /* Zero-order hold of a double integrator at 0.1 s; closed loop A - B K has
     * characteristic z^2 + a1 z + a0, and the Jury conditions |a0| < 1,
     * 1 + a1 + a0 > 0, 1 - a1 + a0 > 0 say both roots are inside the unit circle. */
    float A[4] = { 1, 0.1f, 0, 1 }, B[2] = { 0.005f, 0.1f };
    float Q[4] = { 1, 0, 0, 1 }, K[2];
    CHECK_INT(ctl_lqr_dare(A, B, Q, 1.0f, 2, K, 5000, 1e-7f, NULL), 0);
    float c00 = A[0] - B[0] * K[0], c01 = A[1] - B[0] * K[1];
    float c10 = A[2] - B[1] * K[0], c11 = A[3] - B[1] * K[1];
    float a1 = -(c00 + c11), a0 = c00 * c11 - c01 * c10;
    CHECK(fabsf(a0) < 1.0f);
    CHECK(1.0f + a1 + a0 > 0.0f);
    CHECK(1.0f - a1 + a0 > 0.0f);
    CHECK(K[0] > 0.0f && K[1] > 0.0f);
}

static void test_helpers(void)
{
    CHECK(ctl_clampf(5.0f, -1.0f, 1.0f) == 1.0f);
    CHECK(ctl_signf(-3.0f) == -1.0f && ctl_signf(0.0f) == 0.0f);
    CHECK(ctl_is_sat(1.0f, -1.0f, 1.0f) && !ctl_is_sat(0.5f, -1.0f, 1.0f));
    CHECK(fabsf(ctl_headroom(0.9f, 1.0f) - 0.1f) < 1e-6f);
    CHECK(ctl_headroom(-2.0f, 1.0f) == 0.0f);
}

int main(void)
{
    test_lpf();
    test_slew();
    test_pid_terms();
    test_pid_no_kick();
    test_pid_antiwindup();
    test_pi();
    test_complementary();
    test_kalman();
    test_deadzone();
    test_deadzone_knee();
    test_sfb();
    test_c2d();
    test_lqr_scalar();
    test_lqr_double_integrator();
    test_helpers();
    return t_report("test_control");
}
