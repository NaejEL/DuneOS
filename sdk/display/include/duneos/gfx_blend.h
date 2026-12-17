#pragma once

/*
 * DuneOS SDK — the blend of one RGB565 pixel over another, header only.
 *
 * Alpha is 4 bits: 0 leaves the pixel under, GFX_ALPHA_MAX replaces it. The
 * maths is one multiply per pixel on the red+blue and green channels at once
 * (the 565 pixel spread over 32 bits), with the 0..15 level scaled to 0..32 so
 * that 15 is exactly the source and 0 exactly the destination.
 *
 * Used by <duneos/image.h>'s streamed blit (libimage.c) and by gfx_alpha.c; the
 * host tests include it directly.
 */

#include <stdint.h>

#define GFX_ALPHA_BITS   4
#define GFX_ALPHA_MAX    15u
/* Bytes of one row of 4-bit alpha, two pixels to a byte, low nibble first. */
#define GFX_ALPHA_STRIDE(w)  (((unsigned)(w) + 1u) / 2u)

#define GFX_BLEND_SPREAD 0x07E0F81Fu

static inline uint32_t gfx_blend_spread(uint16_t c)
{
    return ((uint32_t)c | ((uint32_t)c << 16)) & GFX_BLEND_SPREAD;
}

/* 0..15 -> 0..32 */
static inline unsigned gfx_blend_weight(unsigned a)
{
    static const uint8_t k_weight[GFX_ALPHA_MAX + 1] = {
        0, 2, 4, 6, 9, 11, 13, 15, 17, 19, 21, 23, 26, 28, 30, 32,
    };
    return k_weight[a > GFX_ALPHA_MAX ? GFX_ALPHA_MAX : a];
}

static inline uint16_t gfx_blend565(uint16_t dst, uint16_t src, unsigned alpha)
{
    uint32_t d = gfx_blend_spread(dst), s = gfx_blend_spread(src);
    uint32_t r = (d + (((s - d) * gfx_blend_weight(alpha)) >> 5)) & GFX_BLEND_SPREAD;
    return (uint16_t)(r | (r >> 16));
}

/* Pixel x of a packed alpha row. */
static inline unsigned gfx_alpha_at(const uint8_t *row, int x)
{
    return (row[x >> 1] >> ((x & 1) * GFX_ALPHA_BITS)) & GFX_ALPHA_MAX;
}

/* Opacity as a percentage -> 0..15, rounded. */
static inline uint8_t gfx_alpha_from_percent(unsigned pct)
{
    if (pct > 100u) pct = 100u;
    return (uint8_t)((pct * GFX_ALPHA_MAX + 50u) / 100u);
}

/* Lays `px` (w pixels) over the colour `under` where the row `alpha` says so,
 * in place: what a context with nothing readable behind it has to do. */
static inline void gfx_flatten_row(uint16_t *px, const uint8_t *alpha, int w,
                                   uint16_t under)
{
    for (int x = 0; x < w; x++) px[x] = gfx_blend565(under, px[x], gfx_alpha_at(alpha, x));
}
