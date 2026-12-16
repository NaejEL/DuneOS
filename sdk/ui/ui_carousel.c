/*
 * libui — coverflow carousel widget. See <duneos/ui_carousel.h>.
 *
 * Every slot shows a pre-rendered image of exactly its size (ICONS-02): the
 * widget asks the provider for the file of that size and blits it as it is.
 * Nothing here resizes a picture.
 */

#include "duneos/ui_carousel.h"
#include "duneos/ui_themes.h"
#include "duneos/image.h"
#include "duneos/input_ioctl.h"

#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>

/* Draw item idx (icon via the callback, placeholder on miss) centred on
 * (cx, cy) at size×size. */
static void draw_at(gfx_ctx_t *g, const ui_carousel_t *c, int idx,
                    int cx, int cy, int size)
{
    int x = cx - size / 2, y = cy - size / 2;
    const char *path = c->icon_fn ? c->icon_fn(idx, size, c->icon_ctx) : NULL;
    if (path && duneos_image_blit_dr(g, x, y, path) == 0) return;
    uint16_t bg = GFX_RGB(60, 70, 90), fg = GFX_RGB(200, 210, 230);
    gfx_rect(g, x, y, size, size, bg);
    char l[2] = { c->labels[idx][0], '\0' };
    gfx_text(g, x + size / 2 - 4, y + size / 2 - 4, l, fg, bg);
}

/* Primitives, not an asset: a 48x48-only icon pipeline cannot carry a badge,
 * and a marker read from flash would vanish silently on an image without it. */
static void draw_badge(gfx_ctx_t *g, int cx, int cy, int size)
{
    uint16_t amber = GFX_RGB(255, 176, 0);
    int x = cx + size / 2 - 12, y = cy - size / 2;
    gfx_rect(g, x, y, 12, 12, amber);
    gfx_text(g, x + 2, y + 2, "!", GFX_RGB(0, 0, 0), amber);
}

void ui_carousel_init(ui_carousel_t *c, int x, int y, int w, int h)
{
    memset(c, 0, sizeof(*c));
    c->x = x; c->y = y; c->w = w; c->h = h;
}

void ui_carousel_set_items(ui_carousel_t *c, const char *const *labels, int n,
                           ui_carousel_icon_fn icon_fn, void *icon_ctx)
{
    c->labels   = labels;
    c->icon_fn  = icon_fn;
    c->icon_ctx = icon_ctx;
    c->n        = n;
    if (c->sel >= n) c->sel = n > 0 ? n - 1 : 0;
}

void ui_carousel_draw(ui_t *ui, const ui_carousel_t *c)
{
    gfx_ctx_t        *g  = ui_gfx(ui);
    const ui_theme_t *th = ui_theme(ui);
    uint16_t bg = th->bg;

    if (c->bg_fn) c->bg_fn(ui, c->x, c->y, c->w, c->h, c->bg_ctx);
    else          gfx_rect(g, c->x, c->y, c->w, c->h, bg);
    if (c->n <= 0) return;

    int sizes[UI_ICON_SIZES];
    ui_icon_sizes(c->h, sizes);
    int big    = sizes[0];
    int radius = (c->radius > 0 && c->radius < UI_ICON_SIZES) ? c->radius : UI_ICON_SIZES - 1;
    int gap    = big / 12 + 2;
    int cx     = c->x + c->w / 2;
    int cy     = c->y + c->h * 42 / 100;   /* icon vertical centre */

    /* Sides first (so the larger focused icon overlaps them), each depth
     * smaller. `2*d <= n` lets the carousel wrap: with few apps the same item
     * may appear at both far edges (it's coming around) — that's intended; only
     * `2*d > n` (e.g. depth 2 with 3 apps) would redraw a nearer item, which we
     * skip. */
    int sz, xl = cx - big / 2 - gap, xr = cx + big / 2 + gap;
    for (int d = 1; d <= radius && 2 * d <= c->n; d++) {
        sz = sizes[d];
        int li = ((c->sel - d) % c->n + c->n) % c->n;
        int ri = (c->sel + d) % c->n;
        draw_at(g, c, ri, xr + sz / 2, cy, sz); xr += sz + gap;
        draw_at(g, c, li, xl - sz / 2, cy, sz); xl -= sz + gap;
    }
    draw_at(g, c, c->sel, cx, cy, big);
    if (c->badge_fn && c->badge_fn(c->sel, c->icon_ctx))
        draw_badge(g, cx, cy, big);

    ui_label(ui, c->x, cy + big / 2 + 6, c->w, c->labels[c->sel],
             UI_ALIGN_CENTER, th->fg, bg);
}

ui_carousel_event_t ui_carousel_key(ui_carousel_t *c, uint16_t key)
{
    if (c->n <= 0) return UI_CAROUSEL_NONE;
    switch (key) {
    case KEY_LEFT:
    case KEY_UP:
        c->sel = (c->sel - 1 + c->n) % c->n;
        return UI_CAROUSEL_MOVED;
    case KEY_RIGHT:
    case KEY_DOWN:
        c->sel = (c->sel + 1) % c->n;
        return UI_CAROUSEL_MOVED;
    case KEY_ENTER:
        return UI_CAROUSEL_SELECT;
    case KEY_ESC:
        return UI_CAROUSEL_CANCEL;
    }
    return UI_CAROUSEL_NONE;
}

/* One axis: both pairs move the carousel, as both arrow pairs already do. */
ui_carousel_event_t ui_carousel_intent(ui_carousel_t *c, const duneos_intent_t *it)
{
    if (!it) return UI_CAROUSEL_NONE;
    switch (it->kind) {
    case INPUT_INTENT_PREV:
    case INPUT_INTENT_ALT_PREV: return ui_carousel_key(c, KEY_LEFT);
    case INPUT_INTENT_NEXT:
    case INPUT_INTENT_ALT_NEXT: return ui_carousel_key(c, KEY_RIGHT);
    case INPUT_INTENT_VALIDATE: return ui_carousel_key(c, KEY_ENTER);
    case INPUT_INTENT_BACK:     return ui_carousel_key(c, KEY_ESC);
    default:                    return UI_CAROUSEL_NONE;
    }
}

/* ----- icon resolution (ADR 023 addendum, ICONS-02) ----------------------- */

static bool file_exists(const char *p)
{
    int fd = open(p, O_RDONLY);
    if (fd < 0) return false;
    close(fd);
    return true;
}

#define SD_ICON_FMT    "/sd/share/icons/%s/%d/%s.dr"
#define FLASH_ICON_FMT "/share/icons/%s/%d/%s.dr"
#define GENERIC_ICON   "application"

/* One candidate per answer, in search order: the cache remembers which one
 * answered so a repaint builds the path without probing the card again. */
enum {
    SRC_SD_NAMED = 0, SRC_FLASH_NAMED, SRC_SD_GENERIC, SRC_FLASH_GENERIC,
    SRC_FLASH_DEFAULT_GENERIC, SRC_NONE,
};
#define CACHE_MISSED 0x80u

static const char *src_fmt(unsigned src)
{
    return (src == SRC_SD_NAMED || src == SRC_SD_GENERIC) ? SD_ICON_FMT
                                                          : FLASH_ICON_FMT;
}

static void src_path(unsigned src, const char *theme, const char *icon_name,
                     int size, char *out, int outsz)
{
    bool named = src == SRC_SD_NAMED || src == SRC_FLASH_NAMED;
    if (src == SRC_FLASH_DEFAULT_GENERIC) theme = UI_THEME_DEFAULT;
    snprintf(out, outsz, src_fmt(src), theme, size, named ? icon_name : GENERIC_ICON);
}

static unsigned resolve_src(const char *theme, const char *icon_name, int size,
                            ui_exists_fn exists, bool want, char *out, int outsz)
{
    for (unsigned src = want ? SRC_SD_NAMED : SRC_SD_GENERIC; src < SRC_NONE; src++) {
        src_path(src, theme, icon_name, size, out, outsz);
        if (exists(out)) return src;
    }
    return SRC_NONE;
}

bool ui_icon_path_with(const char *theme, const char *icon_name, int size,
                       char *out, int outsz, ui_exists_fn exists, bool *missed)
{
    uint8_t entry = UI_ICON_UNRESOLVED;
    return ui_icon_path_cached(&entry, theme, icon_name, size, out, outsz, exists,
                               missed);
}

bool ui_icon_path_cached(uint8_t *entry, const char *theme, const char *icon_name,
                         int size, char *out, int outsz, ui_exists_fn exists,
                         bool *missed)
{
    bool want = icon_name && icon_name[0];
    if (*entry == UI_ICON_UNRESOLVED) {
        unsigned src = resolve_src(theme, icon_name, size, exists, want, out, outsz);
        *entry = (uint8_t)(src | (want && src >= SRC_SD_GENERIC ? CACHE_MISSED : 0));
    }
    unsigned src = *entry & ~CACHE_MISSED;
    if (missed) *missed = (*entry & CACHE_MISSED) != 0;
    if (src == SRC_NONE) return false;
    src_path(src, theme, icon_name, size, out, outsz);
    return true;
}

bool ui_icon_path(const char *icon_name, int size, char *out, int outsz,
                  bool *missed)
{
    return ui_icon_path_with(ui_icon_theme(), icon_name, size, out, outsz,
                             file_exists, missed);
}

bool ui_icon_path_theme(uint8_t *entry, const char *icon_name, int size, char *out,
                        int outsz, bool *missed)
{
    return ui_icon_path_cached(entry, ui_icon_theme(), icon_name, size, out, outsz,
                               file_exists, missed);
}
