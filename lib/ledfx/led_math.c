/* 8/16-bit arithmetic, interpolation, easing, waves and beat generators. */
#include "duneos/led.h"

/* 32767 sin(2 pi theta24 / 2^24), in Q16. One quadrant is a 65-entry table; the
 * chord between two entries lies under the arc, so the sagitta
 * sin * (h^2 / 2) * u (1 - u) is added back (h = one entry step in radians,
 * u the position inside it): the error is then under 1 LSB of 32767. */
static int64_t sin_q24(uint32_t theta24)
{
    unsigned quadrant = (theta24 >> 22) & 3u;
    uint32_t off = theta24 & 0x3FFFFFu;
    if (quadrant & 1u) off = (1u << 22) - off;
    unsigned idx = off >> 16;
    int64_t frac = off & 0xFFFFu;
    int64_t v16 = (int64_t)led_tab_sin_quarter[idx] * 65536;
    if (idx < 64) {
        int64_t next = led_tab_sin_quarter[idx + 1];
        v16 += (next - led_tab_sin_quarter[idx]) * frac;
        int64_t uu = (frac * (65536 - frac)) >> 8;
        v16 += ((v16 >> 8) * uu * 316) >> 36;
    }
    return quadrant >= 2 ? -v16 : v16;
}

uint8_t led_scale8(uint8_t x, uint8_t s)
{
    return (uint8_t)(((unsigned)x * ((unsigned)s + 1u)) >> 8);
}

uint8_t led_scale8_video(uint8_t x, uint8_t s)
{
    return (uint8_t)((((unsigned)x * s) >> 8) + ((x && s) ? 1u : 0u));
}

uint8_t led_qadd8(uint8_t a, uint8_t b)
{
    unsigned t = (unsigned)a + b;
    return (uint8_t)(t > 255u ? 255u : t);
}

uint8_t led_qsub8(uint8_t a, uint8_t b)
{
    return a > b ? (uint8_t)(a - b) : 0;
}

uint16_t led_scale16(uint16_t x, uint16_t s)
{
    return (uint16_t)(((uint32_t)x * ((uint32_t)s + 1u)) >> 16);
}

uint16_t led_scale16by8(uint16_t x, uint8_t s)
{
    return (uint16_t)(((uint32_t)x * ((uint32_t)s + 1u)) >> 8);
}

uint8_t led_map8(uint8_t x, uint8_t lo, uint8_t hi)
{
    if (hi >= lo) return (uint8_t)(lo + led_scale8(x, (uint8_t)(hi - lo)));
    return (uint8_t)(lo - led_scale8(x, (uint8_t)(lo - hi)));
}

uint16_t led_remap16(uint16_t v, uint16_t in_lo, uint16_t in_hi, uint16_t out_lo, uint16_t out_hi)
{
    if (in_hi == in_lo) return out_lo;
    int64_t span_in = (int64_t)in_hi - in_lo;
    int64_t pos = (int64_t)v - in_lo;
    if (span_in < 0) {
        span_in = -span_in;
        pos = -pos;
    }
    if (pos < 0) pos = 0;
    if (pos > span_in) pos = span_in;
    int64_t span_out = (int64_t)out_hi - out_lo;
    int64_t num = pos * span_out;
    int64_t half = span_in / 2;
    int64_t q = (num >= 0 ? num + half : num - half) / span_in;
    return (uint16_t)(out_lo + q);
}

uint8_t led_lerp8(uint8_t a, uint8_t b, uint8_t f)
{
    int delta = (int)b - (int)a;
    int num = delta * (int)f;
    int q = (num >= 0 ? num + 127 : num - 127) / 255;
    return (uint8_t)(a + q);
}

uint16_t led_lerp16(uint16_t a, uint16_t b, uint16_t f)
{
    int64_t delta = (int64_t)b - (int64_t)a;
    int64_t num = delta * (int64_t)f;
    int64_t q = (num >= 0 ? num + 32767 : num - 32767) / 65535;
    return (uint16_t)(a + q);
}

/* ----- easing ------------------------------------------------------------- */

uint8_t led_ease8_in_out_quad(uint8_t x)
{
    unsigned i = x < 128 ? x : 255u - x;
    unsigned q = (2u * i * i + 127u) / 255u;
    return (uint8_t)(x < 128 ? q : 255u - q);
}

uint8_t led_ease8_in_out_cubic(uint8_t x)
{
    uint64_t i = x < 128 ? x : 255u - x;
    uint64_t q = (4u * i * i * i + 32512u) / 65025u;
    return (uint8_t)(x < 128 ? q : 255u - q);
}

/* sin(pi t / 2)^2 in [0, max], t = x / x_max: the sine at 24-bit angle precision,
 * squared before the single rounding. */
static uint32_t sine_ease(uint32_t x, uint32_t x_max, uint32_t out_max)
{
    uint64_t angle24 = ((uint64_t)x * (1u << 22) + x_max / 2u) / x_max;
    uint64_t s16 = (uint64_t)sin_q24((uint32_t)angle24);
    uint64_t num = (s16 * s16) >> 16;
    uint64_t den = 32767ull * 32767ull * 65536ull;
    return (uint32_t)((num * out_max + den / 2u) / den);
}

uint8_t led_ease8_in_out_sine(uint8_t x)
{
    return (uint8_t)sine_ease(x, 255u, 255u);
}

uint16_t led_ease16_in_out_quad(uint16_t x)
{
    uint64_t i = x < 32768 ? x : 65535u - x;
    uint64_t q = (2u * i * i + 32767u) / 65535u;
    return (uint16_t)(x < 32768 ? q : 65535u - q);
}

uint16_t led_ease16_in_out_cubic(uint16_t x)
{
    uint64_t i = x < 32768 ? x : 65535u - x;
    uint64_t d = 65535ull * 65535ull;
    uint64_t q = (4u * i * i * i + d / 2u) / d;
    return (uint16_t)(x < 32768 ? q : 65535u - q);
}

uint16_t led_ease16_in_out_sine(uint16_t x)
{
    return (uint16_t)sine_ease(x, 65535u, 65535u);
}

uint16_t led_smoothstep16(uint16_t x)
{
    uint64_t t = x;
    uint64_t d = 65535ull * 65535ull;
    uint64_t num = t * t * (3ull * 65535u - 2u * t);
    return (uint16_t)((num + d / 2u) / d);
}

/* ----- waves -------------------------------------------------------------- */

uint8_t led_triwave8(uint8_t x)
{
    return (uint8_t)((x < 128 ? x : 255u - x) * 2u);
}

uint8_t led_quadwave8(uint8_t x)
{
    return led_ease8_in_out_quad(led_triwave8(x));
}

uint8_t led_cubicwave8(uint8_t x)
{
    return led_ease8_in_out_cubic(led_triwave8(x));
}

int16_t led_sin16(uint16_t theta)
{
    int64_t v16 = sin_q24((uint32_t)theta << 8);
    return (int16_t)((v16 + (v16 >= 0 ? 32768 : -32768)) / 65536);
}

int16_t led_cos16(uint16_t theta)
{
    return led_sin16((uint16_t)(theta + 16384u));
}

uint8_t led_sin8(uint8_t theta)
{
    int s = led_sin16((uint16_t)((unsigned)theta << 8));
    return (uint8_t)((((uint32_t)(s + 32768)) * 255u + 32767u) / 65535u);
}

uint8_t led_cos8(uint8_t theta)
{
    return led_sin8((uint8_t)(theta + 64u));
}

/* ----- beat generators ---------------------------------------------------- */

uint16_t led_beat16(uint16_t bpm88, uint32_t now_ms, uint32_t phase_ms)
{
    /* beats = ms * bpm88 / (60000 * 256); a beat is 65536 units: the factor
     * 65536 / 15360000 reduces to 8 / 1875, which keeps the product in 64 bits. */
    uint64_t t = (uint64_t)(uint32_t)(now_ms + phase_ms) * bpm88;
    return (uint16_t)((t * 8u) / 1875u);
}

uint8_t led_beat8(uint16_t bpm88, uint32_t now_ms, uint32_t phase_ms)
{
    return (uint8_t)(led_beat16(bpm88, now_ms, phase_ms) >> 8);
}

uint16_t led_beatsin16(uint16_t bpm88, uint16_t lo, uint16_t hi, uint32_t now_ms, uint32_t phase_ms)
{
    uint32_t v = (uint32_t)((int32_t)led_sin16(led_beat16(bpm88, now_ms, phase_ms)) + 32768);
    uint32_t range = (uint32_t)(hi - lo);
    return (uint16_t)(lo + ((v * range) >> 16));
}

uint8_t led_beatsin8(uint16_t bpm88, uint8_t lo, uint8_t hi, uint32_t now_ms, uint32_t phase_ms)
{
    uint32_t v = (uint32_t)((int32_t)led_sin16(led_beat16(bpm88, now_ms, phase_ms)) + 32768);
    uint32_t range = (uint32_t)(hi - lo);
    return (uint8_t)(lo + ((v * range) >> 16));
}
