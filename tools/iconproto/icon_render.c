#include "icon_render.h"

#include <string.h>

#include "icon_math.h"
#include "nanosvgrast.h"

#define KAPPA 0.55228475f
#define GRID  24

typedef struct {
    float pts[50];
    int   n;
} rrect_t;

static void rr_cubic(rrect_t *p, float x1, float y1, float x2, float y2, float x, float y)
{
    p->pts[p->n * 2 + 0] = x1; p->pts[p->n * 2 + 1] = y1; p->n++;
    p->pts[p->n * 2 + 0] = x2; p->pts[p->n * 2 + 1] = y2; p->n++;
    p->pts[p->n * 2 + 0] = x;  p->pts[p->n * 2 + 1] = y;  p->n++;
}

static void rr_line(rrect_t *p, float x0, float y0, float x, float y)
{
    rr_cubic(p, x0 + (x - x0) * (1.0f / 3.0f), y0 + (y - y0) * (1.0f / 3.0f),
             x0 + (x - x0) * (2.0f / 3.0f), y0 + (y - y0) * (2.0f / 3.0f), x, y);
}

static void rr_build(rrect_t *p, float x, float y, float w, float h, float r)
{
    float k = KAPPA * r;
    p->pts[0] = x + r; p->pts[1] = y;
    p->n = 1;
    rr_line(p, x + r, y, x + w - r, y);
    rr_cubic(p, x + w - r + k, y, x + w, y + r - k, x + w, y + r);
    rr_line(p, x + w, y + r, x + w, y + h - r);
    rr_cubic(p, x + w, y + h - r + k, x + w - r + k, y + h, x + w - r, y + h);
    rr_line(p, x + w - r, y + h, x + r, y + h);
    rr_cubic(p, x + r - k, y + h, x, y + h - r + k, x, y + h - r);
    rr_line(p, x, y + h - r, x, y + r);
    rr_cubic(p, x, y + r - k, x + r - k, y, x + r, y);
}

uint16_t icon_rgb565(uint32_t rgb)
{
    uint32_t r = (rgb >> 16) & 0xffu, g = (rgb >> 8) & 0xffu, b = rgb & 0xffu;
    return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

/* NSVGshape.fillColor is 0xAARRGGBB here (upstream packs ABGR): swapping R and B
 * is a byte swap, which gcc turns into a __bswapsi2 call, a libgcc symbol the
 * loader cannot resolve. */
static unsigned int argb(uint32_t rgb)
{
    return 0xff000000u | rgb;
}

int icon_glyph_px(int size_px)
{
    int inner = size_px - 2 * ICON_BORDER_PX;
    if (inner >= GRID) return inner / GRID * GRID;
    return inner * 3 / 4;
}

static uint32_t role_rgb(const icon_palette_t *pal, icon_role_t role)
{
    switch (role) {
    case ICON_ROLE_ACCENT: return pal->accent;
    case ICON_ROLE_TILE:   return pal->tile;
    case ICON_ROLE_BORDER: return pal->border;
    case ICON_ROLE_CAT:    return pal->cat;
    default:               return pal->fg;
    }
}

static int raster_fail(icon_svg_diag_t *diag)
{
    if (diag) {
        memset(diag, 0, sizeof *diag);
        diag->code = ICON_E_NOMEM;
        memcpy(diag->element, "raster", 7);
    }
    return ICON_E_NOMEM;
}

static int icon_render_impl(const char *svg, int size_px, const icon_palette_t *pal,
                            uint16_t *rgb565_out, uint8_t *alpha_out, NSVGarena *arena,
                            icon_svg_diag_t *diag, icon_render_stats_t *stats);

/* Covers the tile's outer shape in white over black: the green channel of each
 * pixel is then its coverage, 6 bits, which becomes the 4-bit alpha. */
static int coverage_to_alpha(NSVGrasterizer *r, const NSVGpath *outer, int size_px,
                             uint16_t *scratch, uint8_t *alpha)
{
    NSVGshape sc = { argb(0xffffffu), NSVG_FILLRULE_NONZERO, NSVG_FLAGS_VISIBLE,
                     (NSVGpath *)outer, NULL };
    NSVGimage img;
    int x, y, stride = ICON_ALPHA_STRIDE(size_px);

    memset(scratch, 0, (size_t)size_px * (size_t)size_px * sizeof *scratch);
    img.shapes = &sc;
    if (nsvgRasterize565(r, &img, 0.0f, 0.0f, 1.0f, scratch, size_px, size_px, size_px))
        return -1;
    memset(alpha, 0, (size_t)stride * (size_t)size_px);
    for (y = 0; y < size_px; y++)
        for (x = 0; x < size_px; x++) {
            unsigned g6 = (scratch[y * size_px + x] >> 5) & 63u;
            unsigned a4 = (g6 * ICON_ALPHA_MAX + 31u) / 63u;
            alpha[y * stride + (x >> 1)] |= (uint8_t)(a4 << ((x & 1) * 4));
        }
    return 0;
}

int icon_render(const char *svg, int size_px, const icon_palette_t *pal,
                uint16_t *rgb565_out, NSVGarena *arena, icon_svg_diag_t *diag)
{
    return icon_render_stats(svg, size_px, pal, rgb565_out, arena, diag, NULL);
}

int icon_render_alpha(const char *svg, int size_px, const icon_palette_t *pal,
                      uint16_t *rgb565_out, uint8_t *alpha_out, NSVGarena *arena,
                      icon_svg_diag_t *diag)
{
    return icon_render_impl(svg, size_px, pal, rgb565_out, alpha_out, arena, diag, NULL);
}

int icon_render_stats(const char *svg, int size_px, const icon_palette_t *pal,
                      uint16_t *rgb565_out, NSVGarena *arena, icon_svg_diag_t *diag,
                      icon_render_stats_t *stats)
{
    return icon_render_impl(svg, size_px, pal, rgb565_out, NULL, arena, diag, stats);
}

static int icon_render_impl(const char *svg, int size_px, const icon_palette_t *pal,
                            uint16_t *rgb565_out, uint8_t *alpha_out, NSVGarena *arena,
                            icon_svg_diag_t *diag, icon_render_stats_t *stats)
{
    icon_svg_t *doc;
    NSVGrasterizer *r;
    rrect_t outer, inner;
    NSVGpath po, pi;
    NSVGshape so, si;
    NSVGimage tile_img;
    float radius, scale, gx, gy;
    int rc, i, g, inner_px;
    uint16_t bg;

    if (size_px < ICON_MIN_SIZE || size_px > ICON_MAX_SIZE) return ICON_E_SIZE;

    rc = icon_svg_parse(arena, svg, &doc, diag);
    if (rc) return rc;

    r = nsvgInitRasterizer(arena, ICON_MAX_EDGES, size_px);
    if (!r) return raster_fail(diag);

    radius = (float)(size_px / 8 < 3 ? 3 : size_px / 8);
    rr_build(&outer, 0.0f, 0.0f, (float)size_px, (float)size_px, radius);
    rr_build(&inner, (float)ICON_BORDER_PX, (float)ICON_BORDER_PX,
             (float)(size_px - 2 * ICON_BORDER_PX), (float)(size_px - 2 * ICON_BORDER_PX),
             radius - (float)ICON_BORDER_PX);
    po = (NSVGpath){ outer.pts, outer.n, 1, NULL };
    pi = (NSVGpath){ inner.pts, inner.n, 1, NULL };
    if (alpha_out) {
        /* Colour of the object, not its mix with a background: the corner pixels
         * hold the border colour and the alpha says how much of them is there. */
        if (coverage_to_alpha(r, &po, size_px, rgb565_out, alpha_out)) return raster_fail(diag);
        bg = icon_rgb565(pal->border);
    } else {
        bg = icon_rgb565(pal->bg);
    }
    for (i = 0; i < size_px * size_px; i++) rgb565_out[i] = bg;
    si = (NSVGshape){ argb(pal->tile), NSVG_FILLRULE_NONZERO, NSVG_FLAGS_VISIBLE, &pi, NULL };
    so = (NSVGshape){ argb(pal->border), NSVG_FILLRULE_NONZERO, NSVG_FLAGS_VISIBLE, &po, &si };
    tile_img.shapes = &so;
    if (nsvgRasterize565(r, &tile_img, 0.0f, 0.0f, 1.0f, rgb565_out, size_px, size_px, size_px))
        return raster_fail(diag);

    for (i = 0; i < doc->nshapes; i++)
        doc->shapes[i].fillColor = argb(role_rgb(pal, doc->roles[i]));

    g = icon_glyph_px(size_px);
    inner_px = size_px - 2 * ICON_BORDER_PX;
    scale = im_divf((float)g, doc->vb_w > doc->vb_h ? doc->vb_w : doc->vb_h);
    gx = (float)(ICON_BORDER_PX + (inner_px - g) / 2) + ((float)g - doc->vb_w * scale) * 0.5f;
    gy = (float)(ICON_BORDER_PX + (inner_px - g) / 2) + ((float)g - doc->vb_h * scale) * 0.5f;
    if (nsvgRasterize565(r, &doc->image, gx - doc->vb_x * scale, gy - doc->vb_y * scale, scale,
                         rgb565_out, size_px, size_px, size_px))
        return raster_fail(diag);
    if (stats) nsvgRasterizerPeaks(r, &stats->edges, &stats->active);
    return 0;
}
