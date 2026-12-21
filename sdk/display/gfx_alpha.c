/*
 * libgfx — blending primitives. See <duneos/gfx.h> "Blending".
 *
 * Separate from gfx.c so an app that never blends does not carry them. A board
 * whose launcher streams (no /dev/fb0, so nothing to read back) compiles it out:
 * duneos.yaml `sources:` cannot depend on the board, the code can.
 */

#include "duneos/ui_cache_cfg.h"

#ifndef UI_NO_PIXEL_CACHES

#include "duneos/gfx.h"
#include "duneos/font8x8.h"
#include "gfx_priv.h"

#define SHADOW_DX 1
#define SHADOW_DY 1

bool gfx_can_blend(const gfx_ctx_t *ctx)
{
    return ctx && ctx->dst;
}

/* The only frame that holds a row buffer, so the blending path keeps a small one
 * (LEG-37: stack depth under the launcher's draw paths). */
__attribute__((noinline))
static void blit_alpha_flat(gfx_ctx_t *ctx, int x, int y, int w, int h,
                            const uint16_t *pixels, const uint8_t *alpha, uint16_t under)
{
#ifdef GFX_ROW_FITS_PIECE
    if (w > GFX_ROW_PIECE_PX) return;
    unsigned astride = GFX_ALPHA_STRIDE(w);
    uint16_t row[GFX_ROW_PIECE_PX];
    for (int r = 0; r < h; r++) {
        for (int c = 0; c < w; c++) row[c] = pixels[(size_t)r * w + c];
        gfx_flatten_row(row, alpha + (size_t)r * astride, w, under);
        gfx_blit(ctx, x, y + r, w, 1, row);
    }
#else
    unsigned astride = GFX_ALPHA_STRIDE(w);
    uint16_t row[GFX_ROW_PIECE_PX];
    for (int r = 0; r < h; r++) {
        for (int c0 = 0; c0 < w; c0 += GFX_ROW_PIECE_PX) {
            int n = w - c0 < GFX_ROW_PIECE_PX ? w - c0 : GFX_ROW_PIECE_PX;
            const uint8_t *arow = alpha + (size_t)r * astride;
            for (int c = 0; c < n; c++)
                row[c] = gfx_blend565(under, pixels[(size_t)r * w + c0 + c],
                                      gfx_alpha_at(arow, c0 + c));
            gfx_blit(ctx, x + c0, y + r, n, 1, row);
        }
    }
#endif
}

void gfx_blit_alpha(gfx_ctx_t *ctx, int x, int y, int w, int h,
                    const uint16_t *pixels, const uint8_t *alpha, uint16_t under)
{
    if (!ctx || !pixels || !alpha || w <= 0 || h <= 0) return;
    unsigned astride = GFX_ALPHA_STRIDE(w);

    if (!ctx->dst) {
        blit_alpha_flat(ctx, x, y, w, h, pixels, alpha, under);
        return;
    }

    int x1 = x, y1 = y, x2 = x + w, y2 = y + h;
    if (!clip_rect(ctx, &x1, &y1, &x2, &y2)) return;
    for (int row = y1; row < y2; row++) {
        const uint16_t *src = pixels + (size_t)(row - y) * w;
        const uint8_t *arow = alpha + (size_t)(row - y) * astride;
        uint16_t *d = pix(ctx, x1, row);
        for (int col = x1; col < x2; col++, d++) {
            unsigned a = gfx_alpha_at(arow, col - x);
            if (a == GFX_ALPHA_MAX) *d = src[col - x];
            else if (a) *d = gfx_blend565(*d, src[col - x], a);
        }
    }
}

void gfx_rect_alpha(gfx_ctx_t *ctx, int x, int y, int w, int h, uint16_t color,
                    uint8_t alpha)
{
    if (!ctx || w <= 0 || h <= 0) return;
    if (!ctx->dst) {
        gfx_rect(ctx, x, y, w, h, color);
        return;
    }
    int x1 = x, y1 = y, x2 = x + w, y2 = y + h;
    if (!clip_rect(ctx, &x1, &y1, &x2, &y2)) return;
    for (int row = y1; row < y2; row++) {
        uint16_t *d = pix(ctx, x1, row);
        for (int col = x1; col < x2; col++, d++) *d = gfx_blend565(*d, color, alpha);
    }
}

static void glyph_over(gfx_ctx_t *ctx, int gx, int gy, const uint8_t *glyph, uint16_t color)
{
    for (int row = 0; row < GFX_FONT_H; row++) {
        int py = gy + row;
        if (py < ctx->cy1 || py >= ctx->cy2) continue;
        for (int col = 0; col < GFX_FONT_W; col++) {
            int px = gx + col;
            if (px < ctx->cx1 || px >= ctx->cx2 || !((glyph[row] >> col) & 1)) continue;
            *pix(ctx, px, py) = color;
        }
    }
}

void gfx_text_over(gfx_ctx_t *ctx, int x, int y, const char *s,
                   uint16_t fg, uint16_t shadow)
{
    if (!ctx || !s) return;
    if (!ctx->dst) {
        gfx_text(ctx, x, y, s, fg, shadow);
        return;
    }
    for (int cx = x; *s; s++, cx += GFX_FONT_W) {
        unsigned char c = (unsigned char)*s;
        if (c < ' ' || c > 127) c = '?';
        if (cx + GFX_FONT_W + SHADOW_DX <= ctx->cx1 || cx >= ctx->cx2) continue;
        const uint8_t *glyph = font8x8_basic[c - ' '];
        glyph_over(ctx, cx + SHADOW_DX, y + SHADOW_DY, glyph, shadow);
        glyph_over(ctx, cx, y, glyph, fg);
    }
}

const gfx_blend_ops_t gfx_blend_ops = {
    .can_blend  = gfx_can_blend,
    .blit_alpha = gfx_blit_alpha,
    .rect_alpha = gfx_rect_alpha,
    .text_over  = gfx_text_over,
};

#endif /* UI_NO_PIXEL_CACHES */
