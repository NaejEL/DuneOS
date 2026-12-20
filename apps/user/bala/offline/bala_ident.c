#include "bala_ident.h"

#include <errno.h>
#include <math.h>

#define GRAVITY 9.80665f
#define TWO_PI  6.2831853f

int bala_ident_from_swing(float period_s, float *l)
{
    if (!(period_s > 0.0f)) return -EINVAL;
    float t = period_s / TWO_PI;
    float v = GRAVITY * t * t;
    if (v < BALA_IDENT_L_MIN || v > BALA_IDENT_L_MAX) return -EINVAL;
    *l = v;
    return 0;
}

int bala_ident_from_growth(float lambda, float *l)
{
    if (!(lambda > 0.0f)) return -EINVAL;
    float v = GRAVITY / (lambda * lambda);
    if (v < BALA_IDENT_L_MIN || v > BALA_IDENT_L_MAX) return -EINVAL;
    *l = v;
    return 0;
}

int bala_ident_growth_rate(const float *theta, size_t n, float dt, float lo, float hi, float *lambda)
{
    if (!(dt > 0.0f) || !(lo > 0.0f) || !(hi > lo)) return -EINVAL;
    double st = 0, sy = 0, stt = 0, sty = 0;
    size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        float a = fabsf(theta[i]);
        if (a < lo || a > hi) continue;
        double t = (double)i * (double)dt, y = log((double)a);
        st += t; sy += y; stt += t * t; sty += t * y;
        k++;
    }
    if (k < 5) return -ENODATA;
    double den = (double)k * stt - st * st;
    if (den <= 0.0) return -ENODATA;
    double slope = ((double)k * sty - st * sy) / den;
    if (!(slope > 1e-3)) return -ERANGE;
    *lambda = (float)slope;
    return 0;
}

void bala_ident_apply_length(bala_model_t *m, float l_eq)
{
    float k2 = m->i_body / m->m_body;
    float disc = l_eq * l_eq - 4.0f * k2;
    float l = disc >= 0.0f ? 0.5f * (l_eq + sqrtf(disc)) : 0.5f * l_eq;
    m->l_com = l;
    m->i_body = m->m_body * l * (l_eq - l);
}
