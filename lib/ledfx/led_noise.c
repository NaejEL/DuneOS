/* A small PRNG and hash-based gradient noise (no permutation table). */
#include "duneos/led.h"

static uint32_t mix32(uint32_t h)
{
    h ^= h >> 16;
    h *= 0x85EBCA6Bu;
    h ^= h >> 13;
    h *= 0xC2B2AE35u;
    h ^= h >> 16;
    return h;
}

void led_rng_seed(led_rng_t *rng, uint32_t seed)
{
    uint32_t s = mix32(seed + 0x9E3779B9u);
    rng->s = s ? s : 0x6D2B79F5u;
}

uint32_t led_random32(led_rng_t *rng)
{
    uint32_t x = rng->s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rng->s = x;
    return mix32(x);
}

uint16_t led_random16(led_rng_t *rng)
{
    return (uint16_t)(led_random32(rng) >> 16);
}

uint8_t led_random8(led_rng_t *rng)
{
    return (uint8_t)(led_random32(rng) >> 24);
}

uint8_t led_random8_range(led_rng_t *rng, uint8_t lo, uint8_t hi)
{
    if (hi <= lo) return lo;
    unsigned span = (unsigned)(hi - lo);
    return (uint8_t)(lo + (((unsigned)led_random8(rng) * span) >> 8));
}

/* ----- noise -------------------------------------------------------------- */

static uint32_t lattice(uint32_t x, uint32_t y, uint32_t seed)
{
    return mix32(x * 0x27D4EB2Du ^ mix32(y + 0x165667B1u) ^ mix32(seed + 0x9E3779B9u));
}

static uint16_t clamp_out(int32_t v)
{
    return (uint16_t)(v < 0 ? 0 : (v > 65535 ? 65535 : v));
}

uint16_t led_noise16_1d(uint32_t x, uint32_t seed)
{
    uint32_t i = x >> 8;
    int32_t f = (int32_t)(x & 255u);
    int32_t g0 = (int32_t)(lattice(i, 0, seed) & 255u) - 128;
    int32_t g1 = (int32_t)(lattice(i + 1, 0, seed) & 255u) - 128;
    int32_t n0 = g0 * f;           /* Q15: gradient Q7 times distance Q8 */
    int32_t n1 = g1 * (f - 256);
    int32_t u = (int32_t)led_smoothstep16((uint16_t)(f * 257));
    int32_t n = n0 + (int32_t)(((int64_t)(n1 - n0) * u) / 65535);
    return clamp_out(32768 + 2 * n);
}

static const int8_t grad2[8][2] = {
    { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 }, { 1, 1 }, { -1, 1 }, { 1, -1 }, { -1, -1 },
};

static int32_t corner2(uint32_t ix, uint32_t iy, int32_t dx, int32_t dy, uint32_t seed)
{
    const int8_t *g = grad2[lattice(ix, iy, seed) & 7u];
    return g[0] * dx + g[1] * dy;  /* Q8 */
}

uint16_t led_noise16_2d(uint32_t x, uint32_t y, uint32_t seed)
{
    uint32_t ix = x >> 8, iy = y >> 8;
    int32_t fx = (int32_t)(x & 255u), fy = (int32_t)(y & 255u);
    int32_t ux = (int32_t)led_smoothstep16((uint16_t)(fx * 257));
    int32_t uy = (int32_t)led_smoothstep16((uint16_t)(fy * 257));
    int32_t n00 = corner2(ix, iy, fx, fy, seed);
    int32_t n10 = corner2(ix + 1, iy, fx - 256, fy, seed);
    int32_t n01 = corner2(ix, iy + 1, fx, fy - 256, seed);
    int32_t n11 = corner2(ix + 1, iy + 1, fx - 256, fy - 256, seed);
    int32_t a = n00 + (int32_t)(((int64_t)(n10 - n00) * ux) / 65535);
    int32_t b = n01 + (int32_t)(((int64_t)(n11 - n01) * ux) / 65535);
    int32_t n = a + (int32_t)(((int64_t)(b - a) * uy) / 65535);   /* Q8, 256 = 1.0 */
    return clamp_out(32768 + n * 256);
}

uint8_t led_noise8_1d(uint32_t x, uint32_t seed)
{
    return (uint8_t)(led_noise16_1d(x, seed) >> 8);
}

uint8_t led_noise8_2d(uint32_t x, uint32_t y, uint32_t seed)
{
    return (uint8_t)(led_noise16_2d(x, y, seed) >> 8);
}
