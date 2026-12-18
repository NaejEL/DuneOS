#pragma once

/*
 * libui — the launcher wallpaper (SETTINGS-08, ADR 054 addendum).
 *
 * The `wallpaper` pref (<duneos/libdune.h> duneos_pref_get) holds a bare file
 * name; the image is /sd/share/wallpapers/<name>, a `.dr` of the panel's size
 * (<duneos/image.h>; this module needs no libimage). The pref is read once per
 * process.
 *
 * Two ways to draw, chosen once per process. By default the draw streams the
 * file one clipped row at a time, in pieces of GFX_ROW_PIECE_PX pixels through a stack
 * buffer, so a wallpaper as wide as the screen streams: no frame buffer, no malloc
 * (the CardPuter's way). After
 * ui_wallpaper_cache() found memory, the picture is decoded once into a buffer of
 * screen width x height pixels and every draw copies the rows it repaints from
 * it, with no file access (TEMBED-UI-02). Link $SDK/ui/ui_wallpaper.c.
 */

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "duneos/ui.h"
#include "duneos/ui_cache_cfg.h"

#define UI_WALLPAPER_DIR      "/sd/share/wallpapers/"
#define UI_WALLPAPER_NAME_MAX 64    /* with the NUL: the pref value limit */

/* A name the pref may hold: no '/', no "..", at most 63 bytes, ends in ".dr"
 * (any case: FAT answers 8.3 upper case). */
bool ui_wallpaper_name_valid(const char *name);

/* The chosen file name, or "" for none (pref absent, unreadable, or not a valid
 * name). Read once per process. */
const char *ui_wallpaper_name(void);

/* Writes /sd/share/wallpapers/<name> to `out` and returns 0, or -ENOENT when
 * there is no wallpaper or `outsz` is too small. */
int ui_wallpaper_path(char *out, int outsz);

/* Persists `name` (NULL or "" = none; needs FS_WRITE) and makes it this
 * process's. -EINVAL for an invalid name; otherwise duneos_pref_set()'s result,
 * with the process's choice unchanged on error. */
int ui_wallpaper_save(const char *name);

/*
 * Paints the rectangle (rx, ry, rw, rh) of a screen of sw x sh from the .dr at
 * `path`, centred on the screen and clipped to the rectangle; what the image
 * does not cover is filled with `bg`. Returns 0, or a negative errno after
 * filling the whole rectangle with `bg` (missing file, bad header, short read).
 */
int ui_wallpaper_blit(gfx_ctx_t *g, const char *path, int sw, int sh,
                      int rx, int ry, int rw, int rh, uint16_t bg);

/* Asks once for the buffer: exactly screen width x height x 2 bytes, taken at
 * this call and never again, and never during a draw. 0 = cached drawing from now
 * on (the picture is decoded at the first draw, and again after the next
 * ui_wallpaper_save()), -ENOMEM = no room, the draw keeps streaming. Only the
 * launcher calls it: an app with a small heap never pays for the buffer. */
#ifdef UI_NO_PIXEL_CACHES
/* Compiled out on a board without /dev/fb0 (ui_cache_cfg.h): the draw streams. */
static inline int ui_wallpaper_cache(ui_t *ui) { (void)ui; return -ENOMEM; }
static inline size_t ui_wallpaper_cache_bytes(void) { return 0; }
#else
int ui_wallpaper_cache(ui_t *ui);

/* Bytes of the buffer, 0 while the draw streams. */
size_t ui_wallpaper_cache_bytes(void);
#endif

/* Files this module opened since the process started (decodes and streamed
 * draws), for a frame log that shows whether a repaint touched the card. */
unsigned ui_wallpaper_opens(void);

/* The chosen wallpaper (or `theme.bg` when there is none) over a rectangle of
 * the screen. Returns 0 when an image was drawn, a negative errno when the
 * rectangle was filled with the plain background. */
int ui_wallpaper_draw(ui_t *ui, int x, int y, int w, int h);
