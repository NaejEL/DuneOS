#pragma once

#include <stdint.h>

typedef struct { float x, y; } tf_vec2_t;

void tf_check(int ok, const char *name, uint32_t got, uint32_t want);
int  tf_failed(void);
int  tf_checks(void);

uint32_t tf_bits(float f);
uint32_t tf_dhi(double d);

int  tf_libm(void);
int  tf_calls(void);
int  tf_threads(void);

float     tf_sum10(float a0, float a1, float a2, float a3, float a4, float a5,
                   float a6, float a7, float a8, float a9);
float     tf_ret_third(int n);
tf_vec2_t tf_vadd(tf_vec2_t a, tf_vec2_t b);
double    tf_mixed(int a, float b, int c, float d, double e, long long f);
double    tf_vsum(int n, ...);
float     tf_apply(float (*fn)(float, float), float a, float b);
float     tf_mul(float a, float b);
