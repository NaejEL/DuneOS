#pragma once

/*
 * DuneOS SDK — libimage: minimal raster image loader.
 *
 * Format: ".dr" (Dune Raster) — 8-byte header + raw RGB565 pixel data.
 *   offset 0  uint16  magic   = 0xD12E  ("Dune Image")
 *   offset 2  uint16  width   in pixels
 *   offset 4  uint16  height  in pixels
 *   offset 6  uint16  format  = 0  (RGB565 little-endian)
 *   offset 8  width*height*2 bytes of RGB565 pixels (host-endian on ESP32)
 *
 * Format 1 (RGB565 + 4-bit alpha) keeps the same 8-byte header with
 * format = 1, and follows it with the image row by row: each row is width
 * RGB565 pixels, then GFX_ALPHA_STRIDE(width) = (width + 1) / 2 bytes of alpha,
 * two pixels to a byte, low nibble first (0 = transparent, 15 = opaque; see
 * <duneos/gfx_blend.h>). A row is one sequential read. The colour of a
 * transparent pixel is not significant; a partly transparent one holds the
 * colour of the object, not its mix with a background. A reader that knows
 * only format 0 refuses a format 1 file (bad format), as it refuses any
 * unknown one; every format 0 file reads as before.
 *
 * Why this and not PNG: a PNG decoder pulls in zlib + ~50-100 KiB of libpng,
 * which is overkill for an embedded app whose only job is to blit a logo.
 * The `.dr` format is what `gfx_blit()` already expects — load is just a
 * malloc + read with header validation. If full PNG support is needed
 * later, see docs/backlog.md → libimage_png.
 *
 * Generation: `python tools/dbt.py img convert in.png out.dr [--resize WxH]`
 *
 * Memory cost: width*height*2 bytes on the app's heap. The app's
 * duneos.yaml must declare a heap_size: large enough to hold the largest
 * image it loads, plus ~4 KiB overhead.
 *
 * Example:
 *   duneos_image_t logo;
 *   if (duneos_image_load_dr("/etc/splash/logo.dr", &logo) == 0) {
 *       gfx_blit(ctx, x, y, logo.width, logo.height, logo.pixels);
 *       duneos_image_free(&logo);
 *   }
 */

#include <stdint.h>
#include <stddef.h>
#include "duneos/gfx.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DUNEOS_IMAGE_MAGIC   0xD12Eu
#define DUNEOS_IMAGE_FMT_RGB565   0u
#define DUNEOS_IMAGE_FMT_RGB565_A4 1u   /* with a 4-bit alpha plane, see above */

typedef struct {
    uint16_t  width;
    uint16_t  height;
    uint16_t  format;       /* echoes the header: RGB565 or RGB565_A4 */
    uint16_t *pixels;       /* malloc'd; free via duneos_image_free */
    uint8_t  *alpha;        /* RGB565_A4 only, else NULL: height rows of
                               GFX_ALPHA_STRIDE(width) bytes; freed with pixels */
} duneos_image_t;

/*
 * Load `path` into out. Returns:
 *    0  success — caller owns out->pixels, must duneos_image_free(&out).
 *   -1  open() failed (file missing, permission, etc.)
 *   -2  header malformed (truncated read, bad magic, unsupported format)
 *   -3  malloc failed
 *   -4  pixel data short read
 *
 * On non-zero return, out is zeroed and pixels is NULL — no free needed.
 */
int  duneos_image_load_dr(const char *path, duneos_image_t *out);

/*
 * Free img->pixels and zero the struct. Safe to call on a zeroed/failed
 * image (no-op).
 */
void duneos_image_free(duneos_image_t *img);

/*
 * Read just the .dr header (no pixel data, no allocation). Fills *w and *h.
 * Returns 0 on success, -1 open failed, -2 header malformed.
 */
int duneos_image_info_dr(const char *path, uint16_t *w, uint16_t *h);

/*
 * Stream a .dr straight to the display, one row at a time — only a single-row
 * buffer is used, so a full-screen image costs ~no heap (unlike _load_dr, which
 * mallocs the whole bitmap). Blits the image's top-left at (x, y). Same return
 * codes as _load_dr. Ideal for boot/full-screen art on low-RAM boards.
 */
int duneos_image_blit_dr(gfx_ctx_t *gfx, int x, int y, const char *path);

/*
 * Same, for an image that may carry alpha: its transparent pixels are laid over
 * the colour `under` before the row is blitted (nothing is read back from the
 * display, so this is the streamed form of a blend). _blit_dr() is this with
 * black, which is what flattening a transparent PNG onto the display always meant.
 * A format 1 image wider than 384 px is refused (-2): its row would not fit the
 * row buffer.
 */
int duneos_image_blit_dr_over(gfx_ctx_t *gfx, int x, int y, const char *path,
                              uint16_t under);

/*
 * The same from an open file, whose image starts `off` bytes in: an icon inside an
 * icon pack (<duneos/icon_pack.h>). The file stays open and is the caller's.
 */
int duneos_image_blit_dr_fd(gfx_ctx_t *gfx, int x, int y, int fd, uint32_t off,
                            uint16_t under);

#ifdef __cplusplus
}
#endif
