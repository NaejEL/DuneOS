#include <math.h>
#include <stdlib.h>
#include <sys/time.h>
#include <unistd.h>

#include "tf.h"

/* The C99 values of each function at the argument, rounded to float (computed in double). */
#define ULPS 2

static void near(const char *name, float got, uint32_t want)
{
    int32_t d = (int32_t)tf_bits(got) - (int32_t)want;
    tf_check(d >= -ULPS && d <= ULPS, name, tf_bits(got), want);
}

static volatile float s_half = 0.5f, s_one = 1.0f, s_ten = 10.0f, s_two = 2.0f, s_four = 4.0f,
                      s_neg = -1.5f;

extern int dprintf(int fd, const char *fmt, ...);

#define BENCH_CALLS 1000

/* Not a check: the microseconds 1000 sinf calls take, to compare with another build. */
static void bench_sinf(void)
{
    struct timeval t0, t1;
    volatile float x = 0.5f, acc = 0.0f;
    gettimeofday(&t0, NULL);
    for (int i = 0; i < BENCH_CALLS; i++) acc += sinf(x + (float)i * 0.001f);
    gettimeofday(&t1, NULL);
    long us = (long)(t1.tv_sec - t0.tv_sec) * 1000000L + (long)(t1.tv_usec - t0.tv_usec);
    dprintf(STDOUT_FILENO, "info %d sinf calls: %ld us\n", BENCH_CALLS, us);
}

int tf_libm(void)
{
    tf_check(powf(s_two, s_ten) == 1024.0f, "powf(2,10)", tf_bits(powf(s_two, s_ten)), tf_bits(1024.0f));
    tf_check(sqrtf(s_four) == 2.0f, "sqrtf(4)", tf_bits(sqrtf(s_four)), tf_bits(2.0f));
    tf_check(floorf(s_neg) == -2.0f, "floorf(-1.5)", tf_bits(floorf(s_neg)), tf_bits(-2.0f));
    char text[] = "3.25";
    tf_check(strtof(text, NULL) == 3.25f, "strtof(\"3.25\")", tf_bits(strtof(text, NULL)), tf_bits(3.25f));

    near("sinf(0.5)", sinf(s_half), 0x3EF57744u);
    near("cosf(0.5)", cosf(s_half), 0x3F60A940u);
    near("expf(1)", expf(s_one), 0x402DF854u);
    near("logf(10)", logf(s_ten), 0x40135D8Eu);
    near("atan2f(1,1)", atan2f(s_one, s_one), 0x3F490FDBu);

    volatile float a = 1.0f + 0x1p-22f;
    tf_check(tf_bits(fmaf(a, a, -1.0f)) == tf_bits(0x1.000002p-21f), "fmaf single rounding",
             tf_bits(fmaf(a, a, -1.0f)), tf_bits(0x1.000002p-21f));
    bench_sinf();
    return tf_failed();
}
