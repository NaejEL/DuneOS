#include <unistd.h>

#include "tf.h"

extern int usleep(unsigned int usec);

/* The values come from volatile reads so no call below is folded away. */
static volatile int s_one = 1;

int tf_calls(void)
{
    const int n = s_one * 3;

    float v[10];
    for (int i = 0; i < 10; i++) v[i] = (float)(i + 1) * (float)s_one;
    tf_check(tf_sum10(v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8], v[9]) == 385.0f,
             "ten float arguments (stack spill)", 0, 0);

    float third = tf_ret_third(n);
    tf_check(tf_bits(third) == 0x3EAAAAABu, "float return", tf_bits(third), 0x3EAAAAABu);

    tf_vec2_t a = { 1.5f * (float)n, 2.0f }, b = { 0.25f, -4.0f };
    tf_vec2_t r = tf_vadd(a, b);
    tf_check(r.x == 4.75f && r.y == -2.0f, "struct of two floats by value", tf_bits(r.x), tf_bits(4.75f));

    double m = tf_mixed(n, 0.5f, 5, 0.25f, 1.5, 7);
    tf_check(m == 274.0, "mixed int, float, double, long long", tf_dhi(m), tf_dhi(274.0));

    float via = tf_apply(tf_mul, 1.5f * (float)n, 2.0f);
    tf_check(via == 9.0f, "float through a function pointer", tf_bits(via), tf_bits(9.0f));

    float fv = 0.1f * (float)n;
    double vs = tf_vsum(3, 1.5, 2.25, (double)fv);
    const double vs_want = 1.5 + 2.25 + (double)fv;
    tf_check(vs == vs_want, "double and promoted float through a variadic", tf_dhi(vs), tf_dhi(vs_want));

    volatile float seed = 1.0f / 7.0f;
    float keep = seed * (float)n;
    float keep2 = keep * keep + 0.125f;
    uint32_t b1 = tf_bits(keep), b2 = tf_bits(keep2);
    (void)write(STDOUT_FILENO, "", 0);
    usleep(1000);
    (void)write(STDOUT_FILENO, "", 0);
    tf_check(tf_bits(keep) == b1 && tf_bits(keep2) == b2 && keep2 == keep * keep + 0.125f,
             "floats live across write and usleep", tf_bits(keep), b1);
    return tf_failed();
}
