#include <stdarg.h>

#include "tf.h"

#define NOINLINE __attribute__((noinline))

NOINLINE float tf_sum10(float a0, float a1, float a2, float a3, float a4, float a5,
                        float a6, float a7, float a8, float a9)
{
    return a0 + 2 * a1 + 3 * a2 + 4 * a3 + 5 * a4 + 6 * a5 + 7 * a6 + 8 * a7 + 9 * a8 + 10 * a9;
}

NOINLINE float tf_ret_third(int n)
{
    return 1.0f / (float)n;
}

NOINLINE tf_vec2_t tf_vadd(tf_vec2_t a, tf_vec2_t b)
{
    tf_vec2_t r = { a.x + b.x, a.y + b.y };
    return r;
}

NOINLINE double tf_mixed(int a, float b, int c, float d, double e, long long f)
{
    return (double)a + (double)b * 2.0 + (double)c * 4.0 + (double)d * 8.0 + e * 16.0
           + (double)f * 32.0;
}

NOINLINE double tf_vsum(int n, ...)
{
    va_list ap;
    double s = 0;
    va_start(ap, n);
    for (int i = 0; i < n; i++) s += va_arg(ap, double);
    va_end(ap);
    return s;
}

NOINLINE float tf_mul(float a, float b)
{
    return a * b;
}

NOINLINE float tf_apply(float (*fn)(float, float), float a, float b)
{
    return fn(a, b);
}
