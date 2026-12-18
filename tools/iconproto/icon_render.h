#ifndef ICON_RENDER_H
#define ICON_RENDER_H

#include <stdint.h>

#include "icon_svg.h"

#define ICON_BORDER_PX    2
#define ICON_MIN_SIZE     16
/* The largest size ICON_ARENA_BYTES renders for every shipped glyph (measured to 192): the
 * text-scale-3 icon cap of a 720..959 px screen. A device builds its row buffer from the
 * board's own cap, never from this. */
#define ICON_MAX_SIZE_WIDE 192
/* A device build for a screen whose short side is under 480 px (every Xtensa board) can
 * only ever display sizes up to 64, so its limit and its row buffers stay what they were;
 * the host renderer, which has no _board.h, takes the full range. */
#if defined(__has_include)
#  if __has_include(<_board.h>)
#    include <_board.h>
#    if defined(DUNEOS_DISPLAY_WIDTH) && defined(DUNEOS_DISPLAY_HEIGHT) && \
        (DUNEOS_DISPLAY_WIDTH < 480 || DUNEOS_DISPLAY_HEIGHT < 480)
#      define ICON_MAX_SIZE   64
#    endif
#  endif
#endif
#ifndef ICON_MAX_SIZE
#define ICON_MAX_SIZE     ICON_MAX_SIZE_WIDE
#endif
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
 * project/icon-renderer-prototype.md). */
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

/* The same icon with the shape of its tile as a 4-bit alpha plane: `alpha_out` takes
 * ICON_ALPHA_STRIDE(size_px) * size_px bytes, rows of two pixels to a byte, low
 * nibble first (the plane of a .dr with alpha, sdk/image/include/duneos/image.h). The
 * pixels outside the rounded tile are transparent, and the pixel colour there is the
 * tile's border colour, never `pal->bg` (which is not used): the colour is the
 * object's, so that a blend over any picture has no halo. */
#define ICON_ALPHA_MAX        15u
#define ICON_ALPHA_STRIDE(w)  (((w) + 1) / 2)
int icon_render_alpha(const char *svg, int size_px, const icon_palette_t *pal,
                      uint16_t *rgb565_out, uint8_t *alpha_out, NSVGarena *arena,
                      icon_svg_diag_t *diag);

typedef struct {
    int edges;
    int active;
} icon_render_stats_t;

/* icon_render() that also reports the rasterizer's work-buffer peaks. */
int icon_render_stats(const char *svg, int size_px, const icon_palette_t *pal,
                      uint16_t *rgb565_out, NSVGarena *arena, icon_svg_diag_t *diag,
                      icon_render_stats_t *stats);

#endif
