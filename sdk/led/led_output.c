/* Output stage (brightness, temporal dither), power estimate and 2-D mapping. */
#include "duneos/led.h"
#include "duneos/ledstrip_core.h"

uint16_t led_apply_brightness16(uint16_t v, uint16_t brightness16)
{
    return led_scale16(v, brightness16);
}

static uint8_t bitrev8(uint8_t x)
{
    x = (uint8_t)(((x & 0xF0u) >> 4) | ((x & 0x0Fu) << 4));
    x = (uint8_t)(((x & 0xCCu) >> 2) | ((x & 0x33u) << 2));
    x = (uint8_t)(((x & 0xAAu) >> 1) | ((x & 0x55u) << 1));
    return x;
}

uint8_t led_dither8(uint16_t v, uint32_t pixel, uint32_t channel, uint32_t frame)
{
    unsigned base = v >> 8;
    unsigned frac = v & 255u;
    uint8_t phase = (uint8_t)(frame + pixel * 37u + channel * 85u);
    unsigned out = base + (bitrev8(phase) < frac ? 1u : 0u);
    return (uint8_t)(out > 255u ? 255u : out);
}

void led_output(const led_rgb16_t *in, uint8_t *out_rgb, size_t n, uint16_t brightness16,
                uint32_t frame)
{
    for (size_t i = 0; i < n; i++) {
        out_rgb[3 * i]     = led_dither8(led_apply_brightness16(in[i].r, brightness16), (uint32_t)i, 0, frame);
        out_rgb[3 * i + 1] = led_dither8(led_apply_brightness16(in[i].g, brightness16), (uint32_t)i, 1, frame);
        out_rgb[3 * i + 2] = led_dither8(led_apply_brightness16(in[i].b, brightness16), (uint32_t)i, 2, frame);
    }
}

static uint8_t round8(uint16_t v)
{
    unsigned r = ((unsigned)v + 128u) >> 8;
    return (uint8_t)(r > 255u ? 255u : r);
}

void led_output_nodither(const led_rgb16_t *in, uint8_t *out_rgb, size_t n, uint16_t brightness16)
{
    for (size_t i = 0; i < n; i++) {
        out_rgb[3 * i]     = round8(led_apply_brightness16(in[i].r, brightness16));
        out_rgb[3 * i + 1] = round8(led_apply_brightness16(in[i].g, brightness16));
        out_rgb[3 * i + 2] = round8(led_apply_brightness16(in[i].b, brightness16));
    }
}

uint32_t led_power_estimate_ma(const uint8_t *rgb, size_t n)
{
    return ledstrip_estimate_ma(rgb, n);
}

uint16_t led_xy(uint8_t x, uint8_t y, uint8_t w, uint8_t h, uint8_t flags)
{
    if (x >= w || y >= h) return LED_XY_INVALID;
    uint32_t cx = x, cy = y, cw = w;
    if (flags & LED_XY_TRANSPOSE) {
        cx = y; cy = x; cw = h;
    }
    if ((flags & LED_XY_SERPENTINE) && (cy & 1u)) cx = cw - 1u - cx;
    return (uint16_t)(cy * cw + cx);
}
