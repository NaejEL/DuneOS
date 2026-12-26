#pragma once

/*
 * libui — coverflow carousel widget (optional module).
 *
 * A horizontal icon carousel: the focused item's icon is shown large and
 * centred with its label below, and its neighbours are shown smaller on each
 * side — the launcher's "coverflow" look, reusable by any app (file picker,
 * level select, …).
 *
 * Labels are a borrowed array `labels[i]`. Icons are fetched lazily through a
 * callback `icon_fn(i, size, ctx)` that returns the path to item i's `.dr`
 * raster of exactly `size` px (see <duneos/image.h>) or NULL — so the widget
 * stores no per-item paths (the app can resolve into a single reused buffer;
 * see ui_icon_path()). The widget blits that file as it is: it never resizes a
 * picture, which is why every slot size is pre-rendered (ICONS-02). A NULL or
 * unreadable icon draws a tinted placeholder with the label's initial.
 *
 * The focused icon is large and centred; `radius` (at most 2) items on each
 * side are shown progressively smaller (coverflow). Responsive (ADR 024): the
 * three slot sizes derive from the widget height with ui_icon_sizes(), the rule
 * dbt applies to the panel to know which sizes to pre-render.
 *
 * This module pulls in libimage and the theme table; add $SDK/ui/ui_carousel.c,
 * $SDK/ui/ui_themes.c and $SDK/image/libimage.c to the app's sources.
 *
 * Usage:
 *   ui_carousel_t car;
 *   ui_carousel_init(&car, 0, bar_h, ui_screen_w(ui), ui_screen_h(ui) - 2*bar_h);
 *   ui_carousel_set_items(&car, labels, n, my_icon_fn, my_ctx);
 *   ui_carousel_draw(ui, &car);
 *   ... on key: switch (ui_carousel_key(&car, code)) { ... } ...
 */

#include <stdint.h>
#include "duneos/ui.h"

/* Returns the .dr path of item `idx` at exactly `size` px (into caller-owned
 * storage, reusable between calls — the widget consumes it before the next
 * call), or NULL. */
typedef const char *(*ui_carousel_icon_fn)(int idx, int size, void *ctx);

/* True when item `idx` carries the warning marker. Drawn on the focused item
 * only: that is where the user decides, and every item passes through focus. */
typedef bool (*ui_carousel_badge_fn)(int idx, void *ctx);

/* Paints the carousel's rectangle (x, y, w, h) in place of the flat `th->bg`
 * fill the draw opens with — a wallpaper (ui_wallpaper_draw). It must leave
 * the whole rectangle painted; icons and label go on top. */
typedef void (*ui_carousel_bg_fn)(ui_t *ui, int x, int y, int w, int h, void *ctx);

/* Optional: the size x size RGB565 pixels of item `idx`'s icon, which the app
 * keeps in RAM (ui_icon_cache_get). NULL means that icon has no usable picture and
 * the placeholder is drawn: with a pixels_fn set the widget never opens a file. The
 * pointer is used at once. */
typedef const uint16_t *(*ui_carousel_pixels_fn)(int idx, int size, const char *path,
                                                 void *ctx);

/* Optional, with pixels_fn: the alpha plane of the picture pixels_fn just returned,
 * height rows of GFX_ALPHA_STRIDE(size) bytes (<duneos/gfx_blend.h>), or NULL when it
 * has none. The picture is then blended over what is on screen (needs ui_set_blend();
 * where nothing can be blended, its transparent pixels come out the theme `bg`). */
typedef const uint8_t *(*ui_carousel_alpha_fn)(int idx, int size, void *ctx);

/* Streams the .dr at `path` (or a pack reference, <duneos/icon_pack.h>) to the
 * display, as duneos_image_blit_dr_over() does. A provider that keeps a file open
 * between its icon_fn and its blits (the launcher's icon pack) closes it when the
 * draw returns. */
typedef int (*ui_carousel_blit_fn)(gfx_ctx_t *g, int x, int y, const char *path,
                                   uint16_t under);

typedef struct {
    int x, y, w, h;                /* area the carousel occupies               */
    const char *const *labels;     /* borrowed item labels                     */
    ui_carousel_icon_fn icon_fn;   /* lazy icon-path provider                   */
    void *icon_ctx;                /* opaque, passed to icon_fn                 */
    int n;
    int sel;                       /* focused item                             */
    int radius;                    /* items shown each side, 1..2; 0 = auto (2) */
    ui_carousel_badge_fn badge_fn; /* optional; NULL = no marker, shares icon_ctx */
    ui_carousel_bg_fn bg_fn;       /* optional; NULL = flat `th->bg` fill        */
    void *bg_ctx;                  /* opaque, passed to bg_fn                   */
    ui_carousel_pixels_fn pixels_fn; /* optional; NULL = every icon streamed     */
    ui_carousel_alpha_fn alpha_fn;   /* optional; NULL = every picture opaque    */
    ui_carousel_blit_fn blit_fn;     /* set by init: duneos_image_blit_dr_over    */
#ifndef UI_TEXT_SCALE_FIXED_ONE
    int icon_scale;                  /* ui_carousel_set_scale(); 0 = 1             */
#endif
#ifdef DUNEOS_HAVE_TOUCH
    int drag;                        /* px the row is off its slots, under a pitch */
#endif
} ui_carousel_t;

#ifdef DUNEOS_HAVE_TOUCH
/* Pixels between the focused item and the next one. */
int ui_carousel_pitch(const ui_carousel_t *c);

/* The item under screen column x, as an offset from the focused one: 0, or -2..2. */
int ui_carousel_hit(const ui_carousel_t *c, int x);
#endif

/* The text scale of the screen the carousel sits on (ui_text_scale(ui_short_side(w, h))): it
 * raises the cap of the icon sizes (ui_icon_sizes_scaled), and must be the scale the
 * ui_t draws its labels at. Call it before the first draw. A no-op, with no field in
 * the struct, on a board that can only be scale 1. */
#ifdef UI_TEXT_SCALE_FIXED_ONE
static inline void ui_carousel_set_scale(ui_carousel_t *c, int scale) { (void)c; (void)scale; }
#else
static inline void ui_carousel_set_scale(ui_carousel_t *c, int scale) { c->icon_scale = scale; }
#endif

void ui_carousel_init(ui_carousel_t *c, int x, int y, int w, int h);
void ui_carousel_set_items(ui_carousel_t *c, const char *const *labels, int n,
                           ui_carousel_icon_fn icon_fn, void *icon_ctx);
void ui_carousel_draw(ui_t *ui, const ui_carousel_t *c);

/* After the selection moved inside the same item list: repaints only the band
 * the icons live in (background first), the icons and the label. What the
 * widget leaves alone (the area above the band, below the label) must be what
 * the last full ui_carousel_draw() left there, which holds while the list and the
 * background did not change. Present the rectangles of ui_carousel_dirty(). */
void ui_carousel_redraw(ui_t *ui, const ui_carousel_t *c);

typedef enum {
    UI_CAROUSEL_DIRTY_MOVE,     /* selection moved: icon band, label, bottom bar  */
    UI_CAROUSEL_DIRTY_SCREEN,   /* another item list: the widget and both bars    */
    UI_CAROUSEL_DIRTY_TOPBAR,   /* the status bar polled a change: top bar only   */
} ui_carousel_dirty_t;

#define UI_CAROUSEL_DIRTY_MAX 3

/* The rectangles to present for a transition, for a screen of screen_w x
 * screen_h whose two bars are bar_h high. Returns how many it wrote to `out`.
 * Pure geometry: no drawing, no gfx. */
int ui_carousel_dirty(const ui_carousel_t *c, int screen_w, int screen_h, int bar_h,
                      ui_carousel_dirty_t kind, ui_rect_t out[UI_CAROUSEL_DIRTY_MAX]);

/* Files the widget opened since the process started (streamed icon blits and
 * the existence probes of ui_icon_path*), for a frame log. */
unsigned ui_carousel_file_opens(void);

typedef enum {
    UI_CAROUSEL_NONE = 0,   /* key ignored                                      */
    UI_CAROUSEL_MOVED,      /* selection changed — redraw                       */
    UI_CAROUSEL_SELECT,     /* Enter on items[sel]                              */
    UI_CAROUSEL_CANCEL,     /* Esc                                              */
} ui_carousel_event_t;

/* Left/Up = previous, Right/Down = next (both wrap), Enter = select, Esc =
 * cancel. Feed key codes from <duneos/input_ioctl.h>. */
ui_carousel_event_t ui_carousel_key(ui_carousel_t *c, uint16_t key);

/* Portable entry point — see ui_list_intent. */
ui_carousel_event_t ui_carousel_intent(ui_carousel_t *c, const duneos_intent_t *it);

/*
 * Resolve an icon to the `.dr` of exactly `size` px in the active theme
 * (ui_icon_theme(), ADR 023 addendum). In order:
 *   1. /sd/share/icons/<theme>/<size>/<icon_name>.dr
 *   2. /share/icons/<theme>/<size>/<icon_name>.dr
 *   3. the generic `application` icon: the SD theme directory, then flash
 *      (which keeps the default theme's only).
 * `icon_name` is the manifest `icon:` field (may be NULL/""). Writes the first
 * existing path to `out` and returns true, or false when not even the generic
 * icon exists (the caller passes NULL to the carousel → placeholder).
 * `*missed` (optional) is true when a name was asked for and only the generic
 * icon answered: the cache lacks that image and iconcache can render it.
 */
bool ui_icon_path(const char *icon_name, int size, char *out, int outsz,
                  bool *missed);

/* The same resolver for an explicit theme, with the existence test injected, so
 * tests/host can pin the search order without a filesystem. */
typedef bool (*ui_exists_fn)(const char *path);
bool ui_icon_path_with(const char *theme, const char *icon_name, int size,
                       char *out, int outsz, ui_exists_fn exists, bool *missed);

/*
 * The same resolution remembered per (item, size), so a repaint does not probe
 * the card again: on the T-Embed the SD shares the display's SPI bus and each
 * probe of a missing file costs a directory walk (TEMBED-UI-01). `entry` is one
 * byte of the caller's table, set to UI_ICON_UNRESOLVED when the table is made
 * and again whenever the cache or the theme may have changed; the first call
 * probes and stores which candidate answered (and whether it was a miss), every
 * later one only formats the path. `missed` reads the same as in ui_icon_path().
 */
#define UI_ICON_UNRESOLVED 0xFFu

bool ui_icon_path_cached(uint8_t *entry, const char *theme, const char *icon_name,
                         int size, char *out, int outsz, ui_exists_fn exists,
                         bool *missed);

/* ui_icon_path_cached() with icon packs: before the per-file chain, and before the
 * generic icon's files, the pack of the theme is asked for the icon (`has_pack` on
 * a reference "<pack path>#<size>:<name>", which `out` then holds); NULL means no
 * pack exists and nothing changes. */
bool ui_icon_path_packed(uint8_t *entry, const char *theme, const char *icon_name,
                         int size, char *out, int outsz, ui_exists_fn exists,
                         ui_exists_fn has_pack, bool *missed);

/* ui_icon_path_packed() for the active theme, on the real filesystem. */
bool ui_icon_path_theme(uint8_t *entry, const char *icon_name, int size, char *out,
                        int outsz, ui_exists_fn has_pack, bool *missed);
