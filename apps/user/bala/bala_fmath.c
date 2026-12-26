#include "bala_fmath.h"

#include <stdint.h>
#include <string.h>

/* Single-precision sqrt, sin, cos and atan2 for the app. The libc ones the app would otherwise link are
 * computed in double on this chip, which pulls the soft-float double routines in (about 3 KB of code); these
 * stay in float, within 2e-6 of libm over the range the controller and the gauge use. */

#define PI_F      3.14159265358979f
#define HALF_PI_F 1.57079632679490f
#define QUART_PI  0.78539816339745f

float bala_sqrtf(float x)
{
    if (!(x > 0.0f)) return 0.0f;
    uint32_t b;
    memcpy(&b, &x, sizeof(b));
    b = (b >> 1) + 0x1fbd1df5u;
    float y;
    memcpy(&y, &b, sizeof(y));
    for (int i = 0; i < 3; i++) y = 0.5f * (y + x / y);
    return y;
}

static float sin_poly(float r)
{
    float z = r * r;
    return r + r * z * (-1.6666654611e-1f + z * (8.3321608736e-3f + z * -1.9515295891e-4f));
}

static float cos_poly(float r)
{
    float z = r * r;
    return 1.0f - 0.5f * z + z * z * (4.166664568298827e-2f + z * (-1.388731625493765e-3f + z * 2.443315711809948e-5f));
}

static float sincos_quadrant(float x, int cosine)
{
    if (x > 1e4f || x < -1e4f) return 0.0f;
    float qf = x * (2.0f / PI_F);
    int q = (int)(qf + (qf < 0.0f ? -0.5f : 0.5f));
    float r = x - (float)q * 1.57079601287841797f;
    r -= (float)q * 3.1391647e-7f;
    int k = (q + (cosine ? 1 : 0)) & 3;
    switch (k) {
    case 0:  return sin_poly(r);
    case 1:  return cos_poly(r);
    case 2:  return -sin_poly(r);
    default: return -cos_poly(r);
    }
}

float bala_sinf(float x) { return sincos_quadrant(x, 0); }
float bala_cosf(float x) { return sincos_quadrant(x, 1); }

static float atan_pos(float x)
{
    float y = 0.0f;
    if (x > 2.414213562373095f) {
        y = HALF_PI_F;
        x = -1.0f / x;
    } else if (x > 0.4142135623730951f) {
        y = QUART_PI;
        x = (x - 1.0f) / (x + 1.0f);
    }
    float z = x * x;
    return y + (((8.05374449538e-2f * z - 1.38776856032e-1f) * z + 1.99777106478e-1f) * z - 3.33329491539e-1f) * z * x + x;
}

float bala_atan2f(float y, float x)
{
    if (x == 0.0f) return y > 0.0f ? HALF_PI_F : (y < 0.0f ? -HALF_PI_F : 0.0f);
    float q = y / x;
    float a = q < 0.0f ? -atan_pos(-q) : atan_pos(q);
    if (x < 0.0f) a += y >= 0.0f ? PI_F : -PI_F;
    return a;
}

#if defined(__XTENSA__)
float sqrtf(float x) { return bala_sqrtf(x); }
float sinf(float x) { return bala_sinf(x); }
float cosf(float x) { return bala_cosf(x); }
float atan2f(float y, float x) { return bala_atan2f(y, x); }
#endif
