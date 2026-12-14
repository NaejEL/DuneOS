#ifndef ICON_MATH_H
#define ICON_MATH_H

/*
 * Single-precision helpers with no libm and no libgcc call: the loader has no
 * soft-float helper table, so a float division (__divsf3) or a sqrtf would be an
 * unresolved import in an app.
 */

#include <stdint.h>

#define IM_PI 3.14159265f

static inline float im_absf(float x) { return x < 0.0f ? -x : x; }

/* a / b to within 1 ulp, exact whenever the quotient is a small integer.
 * Division by zero (or by a subnormal) yields 0. */
static inline float im_divf(float a, float b)
{
    union { float f; uint32_t u; } v;
    float ab = im_absf(b), y, q;
    if (ab < 1e-30f) return 0.0f;
    v.f = ab;
    v.u = 0x7EF311C7u - v.u;
    y = v.f;
    y = y * (2.0f - ab * y);
    y = y * (2.0f - ab * y);
    y = y * (2.0f - ab * y);
    if (b < 0.0f) y = -y;
    q = a * y;
    return q + (a - q * b) * y;
}

static inline float im_sqrtf(float x)
{
    union { float f; uint32_t u; } v;
    float y;
    if (x <= 0.0f) return 0.0f;
    v.f = x;
    v.u = 0x1fbd1df5u + (v.u >> 1);
    y = v.f;
    y = 0.5f * (y + im_divf(x, y));
    y = 0.5f * (y + im_divf(x, y));
    y = 0.5f * (y + im_divf(x, y));
    return y;
}

static inline float im_atan_unit(float z)
{
    float z2 = z * z;
    return z * (0.9998660f + z2 * (-0.3302995f + z2 * (0.1801410f
              + z2 * (-0.0851330f + z2 * 0.0208351f))));
}

static inline float im_atan2f(float y, float x)
{
    float ax = im_absf(x), ay = im_absf(y), a;
    if (ax == 0.0f && ay == 0.0f) return 0.0f;
    a = (ay <= ax) ? im_atan_unit(im_divf(ay, ax))
                   : IM_PI * 0.5f - im_atan_unit(im_divf(ax, ay));
    if (x < 0.0f) a = IM_PI - a;
    if (y < 0.0f) a = -a;
    return a;
}

static inline void im_sincosf(float a, float *s, float *c)
{
    float cs = 1.0f, a2;
    while (a > IM_PI) a -= 2.0f * IM_PI;
    while (a < -IM_PI) a += 2.0f * IM_PI;
    if (a > IM_PI * 0.5f) { a = IM_PI - a; cs = -1.0f; }
    else if (a < -IM_PI * 0.5f) { a = -IM_PI - a; cs = -1.0f; }
    a2 = a * a;
    *s = a * (1.0f + a2 * (-0.16666667f + a2 * (0.008333334f
         + a2 * (-0.00019841270f + a2 * 2.7557319e-6f))));
    *c = cs * (1.0f + a2 * (-0.5f + a2 * (0.041666668f + a2 * (-0.0013888889f
         + a2 * (2.4801587e-5f + a2 * -2.7557319e-7f)))));
}

#endif
