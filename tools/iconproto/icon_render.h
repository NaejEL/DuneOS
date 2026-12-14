#ifndef ICON_RENDER_H
#define ICON_RENDER_H

#include <stdint.h>

#include "icon_svg.h"

#define ICON_BORDER_PX    2
#define ICON_MIN_SIZE     16
#define ICON_MAX_SIZE     64
#define ICON_MAX_EDGES    192

/* Theme colours, 0xRRGGBB. `bg` shows outside the tile's rounded corners. */
typedef struct {
    uint32_t bg;
    uint32_t tile;
    uint32_t border;
    uint32_t fg;
    uint32_t accent;
    uint32_t cat;
} icon_palette_t;

/* The arena a render needs, glyph document included (measured: see
 * docs/dev/icon-renderer-prototype.md). */
#define ICON_ARENA_BYTES  (8 * 1024)

uint16_t icon_rgb565(uint32_t rgb);

/* Side of the glyph inside a tile of `size_px`: the largest whole multiple of
 * the 24-unit grid that fits inside the border, else 3/4 of the inside. */
int icon_glyph_px(int size_px);

/*
 * Draws the style-B icon (background, rounded tile, ICON_BORDER_PX border on
 * whole pixels, the glyph of `svg`) into `rgb565_out`, size_px x size_px,
 * row-major, no padding. `arena` is the only memory used; reset it between
 * renders (arena->high then holds the peak of the last one).
 * Returns 0 or a negative icon_err_t; `diag` (optional) names the offender.
 */
int icon_render(const char *svg, int size_px, const icon_palette_t *pal,
                uint16_t *rgb565_out, NSVGarena *arena, icon_svg_diag_t *diag);

typedef struct {
    int edges;
    int active;
} icon_render_stats_t;

/* icon_render() that also reports the rasterizer's work-buffer peaks. */
int icon_render_stats(const char *svg, int size_px, const icon_palette_t *pal,
                      uint16_t *rgb565_out, NSVGarena *arena, icon_svg_diag_t *diag,
                      icon_render_stats_t *stats);

#endif
