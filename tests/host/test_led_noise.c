/* LED-01 AC19: randomness and hash-based noise. */
#include "tassert.h"
#include "duneos/led.h"

#include <math.h>
#include <stdlib.h>

static void test_rng_determinism(void)
{
    led_rng_t a, b;
    led_rng_seed(&a, 777);
    led_rng_seed(&b, 777);
    int bad = 0;
    for (int i = 0; i < 10000; i++)
        if (led_random32(&a) != led_random32(&b)) bad++;
    CHECK_INT(bad, 0);

    led_rng_t s1, s2;
    led_rng_seed(&s1, 1);
    led_rng_seed(&s2, 2);
    int differ = 0;
    for (int i = 0; i < 4; i++)
        if (led_random32(&s1) != led_random32(&s2)) differ = 1;
    CHECK(differ);
}

static void test_rng_distribution(void)
{
    led_rng_t r;
    led_rng_seed(&r, 12345);
    int buckets[16] = { 0 };
    for (int i = 0; i < 65536; i++) buckets[led_random16(&r) >> 12]++;
    int worst = 0;
    for (int k = 0; k < 16; k++) {
        int d = abs(buckets[k] - 4096);
        if (d > worst) worst = d;
        CHECK(buckets[k] >= 3686 && buckets[k] <= 4506);
    }
    printf("led_random16 16-bucket worst deviation: %d of 4096 (%.2f %%)\n", worst, 100.0 * worst / 4096);

    int b8[16] = { 0 };
    led_rng_seed(&r, 99);
    for (int i = 0; i < 65536; i++) b8[led_random8(&r) >> 4]++;
    for (int k = 0; k < 16; k++) CHECK(b8[k] >= 3686 && b8[k] <= 4506);
}

static void test_seed_zero_and_range(void)
{
    led_rng_t z;
    led_rng_seed(&z, 0);
    CHECK(z.s != 0);
    uint32_t first = led_random32(&z), distinct = 0;
    for (int i = 0; i < 16; i++)
        if (led_random32(&z) != first) distinct++;
    CHECK(distinct > 10);

    led_rng_t r;
    led_rng_seed(&r, 5);
    int bad = 0;
    for (int i = 0; i < 20000; i++) {
        int v = led_random8_range(&r, 10, 20);
        if (v < 10 || v >= 20) bad++;
    }
    CHECK_INT(bad, 0);
    CHECK_INT(led_random8_range(&r, 50, 50), 50);
    CHECK_INT(led_random8_range(&r, 50, 10), 50);
    int seen[10] = { 0 };
    for (int i = 0; i < 20000; i++) seen[led_random8_range(&r, 10, 20) - 10] = 1;
    for (int k = 0; k < 10; k++) CHECK(seen[k]);
}

typedef uint8_t (*noise8_fn)(uint32_t x, uint32_t y, uint32_t seed);

static uint8_t n1(uint32_t x, uint32_t y, uint32_t seed) { (void)y; return led_noise8_1d(x, seed); }
static uint8_t n2(uint32_t x, uint32_t y, uint32_t seed) { return led_noise8_2d(x, y, seed); }

static void check_noise(const char *name, noise8_fn fn)
{
    int mn = 255, mx = 0;
    double sum = 0;
    int max_step = 0;
    enum { N = 100000 };
    for (int i = 0; i < N; i++) {
        uint32_t x = (uint32_t)i * 97u + 5u, y = (uint32_t)i * 53u + 11u;
        int v = fn(x, y, 3);
        if (v < mn) mn = v;
        if (v > mx) mx = v;
        sum += v;
        if (fn(x, y, 3) != v) CHECK(0);
    }
    for (int i = 0; i < N; i++) {
        uint32_t x = (uint32_t)i * 7u, y = (uint32_t)i * 3u;
        int a = fn(x, y, 3), b = fn(x + 1, y, 3), c = fn(x, y + 1, 3);
        if (abs(a - b) > max_step) max_step = abs(a - b);
        if (abs(a - c) > max_step) max_step = abs(a - c);
    }
    double mean = sum / N;
    printf("%s: min %d max %d mean %.1f largest 1/256 step %d\n", name, mn, mx, mean, max_step);
    CHECK(mn <= 40);
    CHECK(mx >= 215);
    CHECK(fabs(mean - 128.0) <= 12.0);
    CHECK(max_step <= 6);

    double sa = 0, sb = 0, saa = 0, sbb = 0, sab = 0;
    enum { M = 10000 };
    for (int i = 0; i < M; i++) {
        uint32_t x = (uint32_t)i * 131u + 17u, y = (uint32_t)i * 77u + 3u;
        double a = fn(x, y, 1), b = fn(x, y, 2);
        sa += a; sb += b; saa += a * a; sbb += b * b; sab += a * b;
    }
    double cov = sab / M - (sa / M) * (sb / M);
    double corr = cov / sqrt((saa / M - (sa / M) * (sa / M)) * (sbb / M - (sb / M) * (sb / M)));
    printf("%s: seed 1 vs 2 correlation %.4f\n", name, corr);
    CHECK(fabs(corr) < 0.2);
}

static void test_noise(void)
{
    check_noise("noise8_1d", n1);
    check_noise("noise8_2d", n2);
}

static void test_noise16_consistent(void)
{
    for (uint32_t x = 0; x < 5000; x += 13) {
        CHECK_INT(led_noise8_1d(x, 4), led_noise16_1d(x, 4) >> 8);
        CHECK_INT(led_noise8_2d(x, x + 9, 4), led_noise16_2d(x, x + 9, 4) >> 8);
    }
    /* on a lattice point the gradient noise is zero, the middle of the range */
    CHECK(abs((int)led_noise16_1d(256 * 40, 1) - 32768) <= 1);
    CHECK(abs((int)led_noise16_2d(256 * 40, 256 * 7, 1) - 32768) <= 1);
}

int main(void)
{
    test_rng_determinism();
    test_rng_distribution();
    test_seed_zero_and_range();
    test_noise();
    test_noise16_consistent();
    return t_report("test_led_noise");
}
