#pragma once

/*
 * DuneOS SDK — libgfx display abstraction.
 *
 * gfx_open() selects the best available display backend at runtime:
 *   - Tier B: /dev/fb0  — kernel PSRAM framebuffer (CONFIG_DUNEOS_DRV_FB=y boards)
 *   - Tier A: /dev/disp0 — kernel streaming driver via libdisp (CONFIG_DUNEOS_DRV_DISP=y)
 *
 * All drawing goes into a userspace back-buffer; gfx_flush() pushes it to
 * the display in one shot. This decouples drawing speed from SPI bandwidth.
 *
 * MEMORY COST — read this before deciding to use libgfx:
 *   The back-buffer is width * height * 2 bytes (RGB565). On the CardPuter
 *   (240x135) that's 63 KiB; on a 320x240 board, 150 KiB. The buffer lives
 *   in the app's userspace heap, so the app's duneos.yaml MUST declare a
 *   `heap_size:` at least that large plus ~16 KiB overhead.
 *
 *   Example for a 240x135 board:
 *     stack_size: 8192
 *     heap_size:  81920    # 64 KiB back-buffer + slack
 *
 *   If the back-buffer is too expensive for your app, skip libgfx and call
 *   <duneos/disp.h> directly with a single-line buffer (see apps/user/g_shell
 *   for an example — it draws line-by-line and uses only ~3 KiB total).
 *
 * Pixel format: RGB565, host byte order (little-endian on ESP32).
 * Convenience colour macros follow the same packing.
 *
 * Example:
 *   gfx_ctx_t *ctx = gfx_open();
 *   if (!ctx) { / no display, or heap_size too small / return; }
 *
 *   uint16_t w, h;
 *   gfx_get_info(ctx, &w, &h);
 *
 *   gfx_fill(ctx, GFX_RGB(0, 0, 0));
 *   gfx_text(ctx, 10, 10, "Hello!", GFX_RGB(255, 255, 255), GFX_RGB(0, 0, 0));
 *   gfx_flush(ctx);
 *   gfx_close(ctx);
 */

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "duneos/gfx_blend.h"

/* Pack r,g,b (0-255 each) → RGB565 host-endian */
#define GFX_RGB(r, g, b) \
    ((uint16_t)(((r) & 0xF8u) << 8) | (((g) & 0xFCu) << 3) | (((b) & 0xF8u) >> 3))

/* One piece of a row, in pixels: the size of every per-row stack buffer in the
 * SDK, and NOT the width of any screen. A row wider than this (the 800 px
 * /dev/fb0 of a MIPI-DSI board) is drawn in pieces of at most this many pixels,
 * so a stack buffer never grows with the panel: gfx_demo once carried
 * `uint16_t row[240]` and a "bump if needed" comment until a 320 px panel
 * overflowed its stack and crashed, and sizing one by the widest screen would do
 * the same the next time a wider panel arrives. */
#define GFX_ROW_PIECE_PX  320

/* Set when the board this app is built for has a screen no wider than one piece: every
 * row is then one piece and the code that cuts a row into several is left out of the
 * build, so a CardPuter or T-Embed app carries none of it. A host build has no _board.h
 * and keeps the general code, so the suites test it. */
#if defined(__has_include)
#  if __has_include(<_board.h>)
#    include <_board.h>
#    if defined(DUNEOS_DISPLAY_WIDTH) && DUNEOS_DISPLAY_WIDTH <= GFX_ROW_PIECE_PX
#      define GFX_ROW_FITS_PIECE 1
#    endif
#  endif
#endif

/* Cell of the built-in font gfx_text draws, in pixels. */
#define GFX_FONT_W  8
#define GFX_FONT_H  8

#define GFX_BLACK   GFX_RGB(  0,   0,   0)
#define GFX_WHITE   GFX_RGB(255, 255, 255)
#define GFX_RED     GFX_RGB(255,   0,   0)
#define GFX_GREEN   GFX_RGB(  0, 255,   0)
#define GFX_BLUE    GFX_RGB(  0,   0, 255)
#define GFX_YELLOW  GFX_RGB(255, 255,   0)
#define GFX_CYAN    GFX_RGB(  0, 255, 255)

typedef struct gfx_ctx gfx_ctx_t;

/*
 * Drawing model. Pick at open time based on the app's memory budget:
 *
 * GFX_MODE_BUFFERED (default) — all drawing goes into a userspace RGB565
 *   back-buffer; gfx_flush() pushes the whole frame to the display. Costs
 *   width*height*2 bytes (e.g. 64 KiB on 240×135). Best for animation and
 *   per-pixel work (gfx_pixel) — every change is cheap until the flush.
 *
 * GFX_MODE_STREAM — no back-buffer; each draw call writes directly to the
 *   display through libdisp. Memory cost is tiny (~one row buffer on the
 *   stack inside each call). On a /dev/fb0 board the draws land in the kernel
 *   framebuffer and reach the panel only at gfx_flush(), so a STREAM app must
 *   flush once per finished update; elsewhere gfx_flush() is a no-op.
 *   gfx_pixel() is
 *   supported but slow (one SPI transaction per pixel) — use sparingly;
 *   prefer gfx_rect / gfx_text / gfx_hline / gfx_vline / gfx_fill which
 *   batch into row writes.
 *
 *   Required so the graphical launcher + multiple gfx apps can coexist on
 *   CardPuter's 320 KiB DRAM (Phase 24.10).
 *
 * GFX_MODE_BANDED — no full back-buffer: the app draws a whole frame from a
 *   callback (gfx_frame) that the library runs once per horizontal band, each
 *   band composed in a small RAM buffer (GFX_BAND_BYTES) and pushed to the panel
 *   in one write. No partial frame is ever visible, for a few KiB instead of 63.
 *   Outside gfx_frame a BANDED context behaves exactly as STREAM.
 *
 * GFX_MODE_AUTO — the library picks: the kernel framebuffer when /dev/fb0
 *   opens (no userspace buffer, the frame appears at one flush), otherwise
 *   BANDED. gfx_effective_mode() says which one it got. See ADR 058.
 */
typedef enum {
    GFX_MODE_BUFFERED = 0,
    GFX_MODE_STREAM   = 1,
    GFX_MODE_AUTO     = 2,
    GFX_MODE_BANDED   = 3,
} gfx_mode_t;

/* Band buffer budget, bytes. Band height = GFX_BAND_BYTES / (width * 2),
 * clamped to [1, height]: 8 lines on 240 px, 6 on 320 px. A band
 * only exists where there is no kernel framebuffer, i.e. on boards without PSRAM. */
#define GFX_BAND_BYTES  3840

/*
 * Open the best available display backend.
 * Returns NULL if no display device is found (/dev/fb0 absent and board.info has no display).
 * In BUFFERED mode allocates a width×height RGB565 back-buffer with malloc().
 * In STREAM mode does not allocate a back-buffer.
 * In BANDED mode (and AUTO without /dev/fb0) allocates one band buffer; if that
 * malloc fails the context is still returned, in STREAM (gfx_effective_mode()).
 */
/* The two bodies behind gfx_open_mode(). A call with a constant GFX_MODE_STREAM
 * reaches gfx_open_stream() only, so the app does not link the BUFFERED, BANDED
 * and AUTO set-up it never uses; any other mode, or one known at run time, goes
 * through gfx_open_moded(), which handles all four. Call gfx_open_mode(). */
gfx_ctx_t *gfx_open_stream(void);
gfx_ctx_t *gfx_open_moded(gfx_mode_t mode);

static inline gfx_ctx_t *gfx_open_mode(gfx_mode_t mode)
{
    return mode == GFX_MODE_STREAM ? gfx_open_stream() : gfx_open_moded(mode);
}

/* Equivalent to gfx_open_mode(GFX_MODE_BUFFERED). */
gfx_ctx_t *gfx_open(void);

/*
 * If gfx_open() returned NULL, this returns a numeric code identifying
 * the failure step — useful for diagnostic exit codes:
 *   1 = /dev/fb0 ioctl(FB_GET_INFO) failed
 *   2 = malloc(ctx) failed (fb0 path)
 *   3 = malloc(back-buffer) failed (fb0 path)
 *   4 = disp_open() returned NULL (libst7789 / chip init failed)
 *   5 = malloc(ctx) failed (disp path)
 *   6 = malloc(back-buffer) failed (disp path)
 *   0 = no recent open attempt failed
 * Returns 0 when gfx_open() succeeded (cleared on entry to gfx_open()).
 */
int gfx_last_error(void);

/* Close the display and free the back-buffer. */
void gfx_close(gfx_ctx_t *ctx);

/* Return display dimensions. */
void gfx_get_info(const gfx_ctx_t *ctx, uint16_t *w, uint16_t *h);

/* Fill the entire back-buffer with a single colour. */
void gfx_fill(gfx_ctx_t *ctx, uint16_t color);

/* Set one pixel in the back-buffer.  Out-of-bounds writes are silently ignored. */
void gfx_pixel(gfx_ctx_t *ctx, int x, int y, uint16_t color);

/* Draw a filled rectangle. Clips to display bounds. */
void gfx_rect(gfx_ctx_t *ctx, int x, int y, int w, int h, uint16_t color);

/*
 * Draw a NUL-terminated string using the built-in 8×8 bitmap font.
 * fg = foreground colour, bg = background colour.
 * Characters outside the display bounds are silently clipped.
 * Newline (\n) advances to the next line.
 */
void gfx_text(gfx_ctx_t *ctx, int x, int y,
              const char *s, uint16_t fg, uint16_t bg);

/* The widest integer scale gfx_text_scaled() draws; a larger one is clamped. */
#define GFX_TEXT_SCALE_MAX  4

/*
 * gfx_text() with every font pixel drawn as a scale x scale square, so a glyph
 * is (8 * scale) px on a side. Scale 1 is exactly gfx_text(). Newline and
 * wrapping advance by the scaled cell. One row of one glyph is composed at a
 * time (at most 8 * GFX_TEXT_SCALE_MAX pixels), whatever the panel width.
 */
void gfx_text_scaled(gfx_ctx_t *ctx, int x, int y,
                     const char *s, uint16_t fg, uint16_t bg, int scale);

/*
 * Push the back-buffer to the display hardware.
 *
 * For libst7789 (Tier A): calls st7789_write_area() with the full buffer.
 * For /dev/fb0   (Tier B): writes the buffer then calls ioctl(FB_FLUSH).
 *
 * Must be called after drawing to make changes visible.
 */
void gfx_flush(gfx_ctx_t *ctx);

/*
 * Present only the rectangle (x, y, w, h), clipped to the screen, after a partial
 * repaint: one FB_FLUSH_RECT on /dev/fb0 (never the whole 108,800 B), nothing on
 * libdisp where STREAM draws already went out. A BUFFERED context on /dev/fb0
 * sends only the rows of the rectangle from its back-buffer, then the one flush; on
 * libdisp it is a full gfx_flush(). The caller repaints that rectangle and nothing else.
 */
void gfx_region(gfx_ctx_t *ctx, int x, int y, int w, int h);

/*
 * Blit an arbitrary RGB565 buffer at (x, y). The caller composes the pixel
 * data — useful for images, sprites, and run-length-encoded patterns. In
 * BUFFERED mode the pixels go into the back-buffer; in STREAM mode they
 * go straight to the display in one SPI transaction. The buffer must hold
 * exactly w*h host-endian RGB565 pixels.
 *
 * Why this exists (Phase 24.10 follow-up): STREAM-mode apps doing per-pixel
 * effects (gradients, image decode) should compose one row at a time on
 * the stack and blit, instead of calling gfx_pixel which costs one SPI
 * transaction per pixel. Same idea for BUFFERED — gfx_blit is just a fast
 * memcpy into the back-buffer.
 */
void gfx_blit(gfx_ctx_t *ctx, int x, int y, int w, int h,
              const uint16_t *pixels);

/*
 * Blending (link $SDK/display/gfx_alpha.c; apps that never blend carry none of it).
 *
 * Alpha is 4 bits, 0 = leave what is there, 15 = replace it (<duneos/gfx_blend.h>).
 * A blend reads the pixel under, so it works only where there is one: a BUFFERED
 * context (the back-buffer), a canvas, or inside a gfx_frame band. In STREAM mode,
 * and on /dev/fb0 under GFX_MODE_AUTO (the kernel's buffer cannot be read back),
 * there is nothing under the pixel: gfx_can_blend() says false and each call below
 * falls back to its opaque form, described with it.
 */
bool gfx_can_blend(const gfx_ctx_t *ctx);

/*
 * gfx_blit() with a per-pixel alpha. `alpha` holds h rows of GFX_ALPHA_STRIDE(w)
 * bytes, two pixels to a byte, low nibble first (the plane of a .dr with alpha).
 * Where nothing can be blended the pixels are laid over the colour `under` and the
 * result is blitted opaque: the rounded corners of an icon come out `under`, as
 * they did before icons had alpha.
 */
void gfx_blit_alpha(gfx_ctx_t *ctx, int x, int y, int w, int h,
                    const uint16_t *pixels, const uint8_t *alpha, uint16_t under);

/* gfx_rect() of `color` at `alpha`. Where nothing can be blended: opaque. */
void gfx_rect_alpha(gfx_ctx_t *ctx, int x, int y, int w, int h, uint16_t color,
                    uint8_t alpha);

/*
 * Text with no box: only the glyph pixels are written, `shadow` first at one pixel
 * right and down, then `fg`. Where nothing can be blended (the pixels around a
 * glyph cannot be left alone) the cell is drawn with `shadow` as its background,
 * as gfx_text() would.
 */
void gfx_text_over(gfx_ctx_t *ctx, int x, int y, const char *s,
                   uint16_t fg, uint16_t shadow);

/* The three above as one table, for a library that must not link them itself
 * (libui hands it to the widgets, <duneos/ui.h> ui_set_blend()). */
typedef struct {
    bool (*can_blend)(const gfx_ctx_t *ctx);
    void (*blit_alpha)(gfx_ctx_t *ctx, int x, int y, int w, int h,
                       const uint16_t *pixels, const uint8_t *alpha, uint16_t under);
    void (*rect_alpha)(gfx_ctx_t *ctx, int x, int y, int w, int h, uint16_t color,
                       uint8_t alpha);
    void (*text_over)(gfx_ctx_t *ctx, int x, int y, const char *s,
                      uint16_t fg, uint16_t shadow);
} gfx_blend_ops_t;

extern const gfx_blend_ops_t gfx_blend_ops;

/*
 * Offscreen canvas — partial rendering / sprite compositing.
 *
 * Flicker on a STREAM-mode display comes from clearing then redrawing the
 * panel each frame: the eye catches the blank intermediate. The fix the big
 * UI libs use (TFT_eSPI sprites, LVGL partial buffers, esp_lcd bounce buffers)
 * is to compose the moving region in an offscreen RAM buffer and push it to
 * the panel in a single contiguous write — the panel never shows a partial
 * frame.
 *
 * A canvas IS a gfx_ctx: pass it to gfx_fill / gfx_rect / gfx_text / gfx_blit
 * exactly like a display context. Draw into it (cheap RAM writes), then
 * gfx_canvas_present() blits it onto the live display at (x, y) in one shot.
 *
 * MEMORY: w*h*2 bytes. Size the canvas to the area that actually changes —
 * a 60×120 well is 14 KiB, vs a full 240×135 frame at 63 KiB. That bound is
 * what makes this viable on a no-PSRAM board.
 *
 * Example (a game well that must not flicker):
 *   gfx_ctx_t *well = gfx_canvas_new(COLS*cell, ROWS*cell);
 *   ... each frame:
 *   gfx_fill(well, bg);
 *   ... draw blocks into `well` ...
 *   gfx_canvas_present(display, well, ox, oy);   // one atomic blit
 *   ... on exit:
 *   gfx_canvas_free(well);
 *
 * Returns NULL on allocation failure or non-positive dimensions.
 */
gfx_ctx_t *gfx_canvas_new(int w, int h);

/* Blit `canvas` onto `display` at (x, y) in a single transaction. */
void gfx_canvas_present(gfx_ctx_t *display, const gfx_ctx_t *canvas, int x, int y);

/* Free a canvas created by gfx_canvas_new(). Do NOT pass to gfx_close(). */
void gfx_canvas_free(gfx_ctx_t *canvas);

/*
 * Frame callback. Draw the WHOLE frame with the gfx_* primitives (and anything
 * built on them: libui, game_cell). The library may call it several times, once
 * per band, with every primitive clipped to the current band: it must repaint
 * every pixel (start with gfx_fill) and must be repeatable — keep state updates,
 * file reads and other I/O outside it, they would be repeated per band.
 */
typedef void (*gfx_frame_fn)(gfx_ctx_t *ctx, void *user);

/*
 * Draw one frame and make it visible. BANDED: callback once per band, one panel
 * write per band. fb0 (AUTO): callback once, then one FB_FLUSH. BUFFERED /
 * STREAM: callback once, then gfx_flush(). A nested call is ignored.
 */
void gfx_frame(gfx_ctx_t *ctx, gfx_frame_fn fn, void *user);

/*
 * Same, for the rectangle (x, y, w, h) only: BANDED covers only the bands that
 * intersect it and writes nothing outside it; fb0 ends with one FB_FLUSH_RECT.
 * The callback still draws in screen coordinates; the clip is the rectangle.
 */
void gfx_frame_region(gfx_ctx_t *ctx, int x, int y, int w, int h,
                      gfx_frame_fn fn, void *user);

/* Set the band height in lines (clamped to the display height), reallocating
 * the band buffer from the app's heap. 0, -EINVAL (not a BANDED context),
 * -EBUSY (inside a frame) or -ENOMEM (the context falls back to STREAM). */
int gfx_set_band_height(gfx_ctx_t *ctx, int lines);

/* The mode in use: BUFFERED, STREAM or BANDED. AUTO on /dev/fb0 reports
 * BUFFERED (the kernel owns the buffer). */
gfx_mode_t gfx_effective_mode(const gfx_ctx_t *ctx);

/* Microseconds the first full-screen gfx_frame() took, 0 before it ran. */
uint32_t gfx_first_frame_us(const gfx_ctx_t *ctx);

/* One diagnostic line: the mode actually chosen (AUTO resolves to AUTO->FB0,
 * BANDED, BUFFERED or STREAM), band lines, buffer bytes and the first frame
 * time, for the app to hand to dlog once. snprintf's return, or -EINVAL. */
int gfx_describe(const gfx_ctx_t *ctx, char *buf, size_t n);
