/* Blending, saturating arithmetic, fades and blur. */
#include "duneos/led.h"

led_rgb8_t led_blend_rgb8(led_rgb8_t a, led_rgb8_t b, uint8_t amount)
{
    led_rgb8_t o = { led_lerp8(a.r, b.r, amount), led_lerp8(a.g, b.g, amount),
                     led_lerp8(a.b, b.b, amount) };
    return o;
}

led_rgb16_t led_blend_rgb16(led_rgb16_t a, led_rgb16_t b, uint16_t amount)
{
    led_rgb16_t o = { led_lerp16(a.r, b.r, amount), led_lerp16(a.g, b.g, amount),
                      led_lerp16(a.b, b.b, amount) };
    return o;
}

led_rgb16_t led_blend_oklab(led_rgb16_t a, led_rgb16_t b, uint16_t amount)
{
    return led_mix(a, b, amount, LED_SPACE_OKLAB, LED_HUE_SHORTEST);
}

void led_nblend_rgb8(led_rgb8_t *dst, led_rgb8_t src, uint8_t amount)
{
    *dst = led_blend_rgb8(*dst, src, amount);
}

void led_nblend_rgb16(led_rgb16_t *dst, led_rgb16_t src, uint16_t amount)
{
    *dst = led_blend_rgb16(*dst, src, amount);
}

led_rgb8_t led_add_sat_rgb8(led_rgb8_t a, led_rgb8_t b)
{
    led_rgb8_t o = { led_qadd8(a.r, b.r), led_qadd8(a.g, b.g), led_qadd8(a.b, b.b) };
    return o;
}

static uint16_t qadd16(uint16_t a, uint16_t b)
{
    uint32_t t = (uint32_t)a + b;
    return (uint16_t)(t > 65535u ? 65535u : t);
}

static uint16_t qsub16(uint16_t a, uint16_t b)
{
    return a > b ? (uint16_t)(a - b) : 0;
}

led_rgb16_t led_add_sat_rgb16(led_rgb16_t a, led_rgb16_t b)
{
    led_rgb16_t o = { qadd16(a.r, b.r), qadd16(a.g, b.g), qadd16(a.b, b.b) };
    return o;
}

led_rgb8_t led_sub_sat_rgb8(led_rgb8_t a, led_rgb8_t b)
{
    led_rgb8_t o = { led_qsub8(a.r, b.r), led_qsub8(a.g, b.g), led_qsub8(a.b, b.b) };
    return o;
}

led_rgb16_t led_sub_sat_rgb16(led_rgb16_t a, led_rgb16_t b)
{
    led_rgb16_t o = { qsub16(a.r, b.r), qsub16(a.g, b.g), qsub16(a.b, b.b) };
    return o;
}

static uint8_t mul8(uint8_t a, uint8_t b)
{
    return (uint8_t)(((unsigned)a * b + 127u) / 255u);
}

static uint8_t screen8(uint8_t a, uint8_t b)
{
    return (uint8_t)(255u - mul8((uint8_t)(255u - a), (uint8_t)(255u - b)));
}

static uint16_t mul16(uint16_t a, uint16_t b)
{
    return (uint16_t)(((uint32_t)a * b + 32767u) / 65535u);
}

static uint16_t screen16(uint16_t a, uint16_t b)
{
    return (uint16_t)(65535u - mul16((uint16_t)(65535u - a), (uint16_t)(65535u - b)));
}

led_rgb8_t led_screen_rgb8(led_rgb8_t a, led_rgb8_t b)
{
    led_rgb8_t o = { screen8(a.r, b.r), screen8(a.g, b.g), screen8(a.b, b.b) };
    return o;
}

led_rgb16_t led_screen_rgb16(led_rgb16_t a, led_rgb16_t b)
{
    led_rgb16_t o = { screen16(a.r, b.r), screen16(a.g, b.g), screen16(a.b, b.b) };
    return o;
}

led_rgb8_t led_multiply_rgb8(led_rgb8_t a, led_rgb8_t b)
{
    led_rgb8_t o = { mul8(a.r, b.r), mul8(a.g, b.g), mul8(a.b, b.b) };
    return o;
}

led_rgb16_t led_multiply_rgb16(led_rgb16_t a, led_rgb16_t b)
{
    led_rgb16_t o = { mul16(a.r, b.r), mul16(a.g, b.g), mul16(a.b, b.b) };
    return o;
}

static uint16_t scale16by8_video(uint16_t x, uint8_t s)
{
    return (uint16_t)((((uint32_t)x * s) >> 8) + ((x && s) ? 1u : 0u));
}

void led_fade_to_black_by_rgb8(led_rgb8_t *px, size_t n, uint8_t fade)
{
    uint8_t keep = (uint8_t)(255u - fade);
    for (size_t i = 0; i < n; i++) {
        px[i].r = led_scale8(px[i].r, keep);
        px[i].g = led_scale8(px[i].g, keep);
        px[i].b = led_scale8(px[i].b, keep);
    }
}

void led_fade_to_black_by_rgb16(led_rgb16_t *px, size_t n, uint8_t fade)
{
    uint8_t keep = (uint8_t)(255u - fade);
    for (size_t i = 0; i < n; i++) {
        px[i].r = led_scale16by8(px[i].r, keep);
        px[i].g = led_scale16by8(px[i].g, keep);
        px[i].b = led_scale16by8(px[i].b, keep);
    }
}

void led_fade_light_by_rgb8(led_rgb8_t *px, size_t n, uint8_t fade)
{
    uint8_t keep = (uint8_t)(255u - fade);
    for (size_t i = 0; i < n; i++) {
        px[i].r = led_scale8_video(px[i].r, keep);
        px[i].g = led_scale8_video(px[i].g, keep);
        px[i].b = led_scale8_video(px[i].b, keep);
    }
}

void led_fade_light_by_rgb16(led_rgb16_t *px, size_t n, uint8_t fade)
{
    uint8_t keep = (uint8_t)(255u - fade);
    for (size_t i = 0; i < n; i++) {
        px[i].r = scale16by8_video(px[i].r, keep);
        px[i].g = scale16by8_video(px[i].g, keep);
        px[i].b = scale16by8_video(px[i].b, keep);
    }
}

/* Per channel: out[i] = x[i] - 2 p[i] + p[i-1] + p[i+1] with p = x * seep >> 8.
 * Integer parts move exactly; only the p of the two end pixels that would leave
 * the strip is lost, so the sum never increases. */
#define BLUR1D_BODY(PX, N, SEEP, CH, MAXV, PREV, CUR, NEXT)                          \
    do {                                                                              \
        uint32_t PREV = 0;                                                            \
        for (size_t i = 0; i < (N); i++) {                                            \
            uint32_t CUR = ((uint32_t)(PX)[i].CH * (SEEP)) >> 8;                      \
            uint32_t NEXT = (i + 1 < (N)) ? ((uint32_t)(PX)[i + 1].CH * (SEEP)) >> 8 : 0; \
            uint32_t v = (uint32_t)(PX)[i].CH - 2u * CUR + PREV + NEXT;               \
            (PX)[i].CH = (v > (MAXV) ? (MAXV) : v);                                   \
            PREV = CUR;                                                               \
        }                                                                             \
    } while (0)

void led_blur1d_rgb8(led_rgb8_t *px, size_t n, uint8_t amount)
{
    uint32_t seep = (uint32_t)amount >> 1;
    BLUR1D_BODY(px, n, seep, r, 255u, pr, cr, nr);
    BLUR1D_BODY(px, n, seep, g, 255u, pg, cg, ng);
    BLUR1D_BODY(px, n, seep, b, 255u, pb, cb, nb);
}

void led_blur1d_rgb16(led_rgb16_t *px, size_t n, uint8_t amount)
{
    uint32_t seep = (uint32_t)amount >> 1;
    BLUR1D_BODY(px, n, seep, r, 65535u, pr, cr, nr);
    BLUR1D_BODY(px, n, seep, g, 65535u, pg, cg, ng);
    BLUR1D_BODY(px, n, seep, b, 65535u, pb, cb, nb);
}
