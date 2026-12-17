#pragma once

/*
 * libui — decoded icon pixels kept in RAM (TEMBED-UI-02).
 *
 * The carousel's slots are pre-rendered `.dr` files of exact sizes (ICONS-02).
 * Without this cache each visible icon is opened and streamed from the card on
 * every repaint; on the T-Embed the card shares the display's SPI bus, so every
 * step of the knob waited on it. The cache decodes a file once, into a slot of
 * its size class, and hands the pixels back on every later request.
 *
 * One block holds everything, allocated by ui_icon_cache_new() and never again:
 * `per_size` slots for each distinct slot size, so a repaint never mallocs. A
 * full size class evicts its least recently used slot. An item is named by a
 * number the caller owns (the launcher: the app index, the categories after
 * them), so the same pixels are found from the category screen and from a
 * carousel. The theme is part of the key: asking under another one drops
 * everything. A picture may carry an alpha plane (a .dr of format 1,
 * <duneos/image.h>); it is kept beside the pixels. A missing or malformed file is never kept as present, but the
 * answer "unusable" is kept too: it is asked once, not on every repaint, until the
 * next ui_icon_cache_reset().
 *
 * Link $SDK/ui/ui_icon_cache.c; the carousel reaches it through its
 * ui_carousel_pixels_fn, so an app without a cache carries none of this code.
 */

#include <stddef.h>
#include <stdint.h>
#include "duneos/ui_cache_cfg.h"

typedef struct ui_icon_cache ui_icon_cache_t;

#ifdef UI_NO_PIXEL_CACHES
/* A board without /dev/fb0 compiles the cache out (ui_cache_cfg.h): the same
 * calls answer "no cache", so the caller keeps streaming and carries none of it. */
static inline size_t ui_icon_cache_bytes(const int *s, int n, int p)
{ (void)s; (void)n; (void)p; return 0; }
static inline ui_icon_cache_t *ui_icon_cache_new(const int *s, int n, int p)
{ (void)s; (void)n; (void)p; return NULL; }
static inline void ui_icon_cache_reset(ui_icon_cache_t *c) { (void)c; }
static inline const uint16_t *ui_icon_cache_get(ui_icon_cache_t *c, const char *t,
                                                int i, int s, const char *p)
{ (void)c; (void)t; (void)i; (void)s; (void)p; return NULL; }
static inline const uint8_t *ui_icon_cache_alpha(const ui_icon_cache_t *c)
{ (void)c; return NULL; }
static inline unsigned ui_icon_cache_opens(const ui_icon_cache_t *c)
{ (void)c; return 0; }
#else
/* Bytes ui_icon_cache_new() would reserve for these slot sizes, 0 for none. */
size_t ui_icon_cache_bytes(const int *sizes, int n_sizes, int per_size);

/* Reserves the whole cache with one malloc. NULL when there is no room: the
 * caller keeps streaming. `sizes` are the carousel's slot sizes
 * (ui_icon_sizes()); equal sizes share one class. */
ui_icon_cache_t *ui_icon_cache_new(const int *sizes, int n_sizes, int per_size);

/* Forgets every picture: call where the resolved icon paths are forgotten, when
 * iconcache may have written new files. */
void ui_icon_cache_reset(ui_icon_cache_t *c);

/* The size x size RGB565 pixels of item `item`, read from the `.dr` at `path`
 * on a miss, or NULL (no class of that size, file missing, not exactly
 * size x size, short read). Valid until the next call. */
const uint16_t *ui_icon_cache_get(ui_icon_cache_t *c, const char *theme, int item,
                                  int size, const char *path);

/* The alpha plane of the picture the last ui_icon_cache_get() returned (height rows
 * of GFX_ALPHA_STRIDE(size) bytes, <duneos/gfx_blend.h>), or NULL when that file is a
 * plain RGB565 one or the call returned NULL. Valid as long as the pixels are. */
const uint8_t *ui_icon_cache_alpha(const ui_icon_cache_t *c);

/* Files opened by misses since the cache was made. */
unsigned ui_icon_cache_opens(const ui_icon_cache_t *c);
#endif
