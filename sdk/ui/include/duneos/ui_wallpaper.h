#pragma once

/*
 * libui — the launcher wallpaper (SETTINGS-08, ADR 054 addendum).
 *
 * The `wallpaper` pref (<duneos/libdune.h> duneos_pref_get) holds a bare file
 * name; the image is /sd/share/wallpapers/<name>, a `.dr` of the panel's size
 * (<duneos/image.h>; this module needs no libimage). The pref is read once per
 * process.
 *
 * The draw streams the file one clipped row at a time through a stack buffer of
 * GFX_MAX_ROW_PX pixels: no frame buffer, no malloc. Link $SDK/ui/ui_wallpaper.c.
 */

#include <stdbool.h>
#include <stdint.h>
#include "duneos/ui.h"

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
 * filling the whole rectangle with `bg` (missing file, bad header, image wider
 * than GFX_MAX_ROW_PX, short read).
 */
int ui_wallpaper_blit(gfx_ctx_t *g, const char *path, int sw, int sh,
                      int rx, int ry, int rw, int rh, uint16_t bg);

/* The chosen wallpaper (or `theme.bg` when there is none) over a rectangle of
 * the screen. Returns 0 when an image was drawn, a negative errno when the
 * rectangle was filled with the plain background. */
int ui_wallpaper_draw(ui_t *ui, int x, int y, int w, int h);
