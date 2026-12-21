#pragma once

/* Helpers of the math areas. Inputs go through a volatile so the compiler
 * cannot fold a call away and leave the library function untested. */

#define PSX_TOL  1e-9
#define PSX_TOLF 2e-5

static inline double o(double x)
{
    volatile double v = x;
    return v;
}

static inline float of(float x)
{
    volatile float v = x;
    return v;
}

static inline int near_d(double a, double b)
{
    double d = a - b;
    if (d < 0) d = -d;
    double m = b < 0 ? -b : b;
    return d <= PSX_TOL * (1.0 + m);
}

static inline int near_f(float a, float b)
{
    double d = (double)a - (double)b;
    if (d < 0) d = -d;
    double m = b < 0 ? -(double)b : (double)b;
    return d <= PSX_TOLF * (1.0 + m);
}

#define ND(a, b) near_d((a), (b))
#define NF(a, b) near_f((a), (b))
