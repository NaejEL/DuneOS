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
#include "duneos/icon_pack.h"
#include "duneos/input_ioctl.h"

#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>

static unsigned s_file_opens;

unsigned ui_carousel_file_opens(void) { return s_file_opens; }

static void draw_placeholder(gfx_ctx_t *g, const ui_carousel_t *c, int idx,
                             int x, int y, int size);

/* Draw item idx (icon via the callback, placeholder on miss) centred on
 * (cx, cy) at size×size. Pixels the app kept in RAM go out in one blit, blended
 * over what is there when the picture has alpha; the file is opened only when it
 * kept none, and streamed rows have nothing under them to blend with, so their
 * transparent pixels become the theme background. */
static void draw_at(ui_t *ui, const ui_carousel_t *c, int idx,
                    int cx, int cy, int size)
{
    gfx_ctx_t *g = ui_gfx(ui);
    int x = cx - size / 2, y = cy - size / 2;
    const char *path = c->icon_fn ? c->icon_fn(idx, size, c->icon_ctx) : NULL;
    if (path && c->pixels_fn) {
        const uint16_t *px = c->pixels_fn(idx, size, path, c->icon_ctx);
        const uint8_t *al = px && c->alpha_fn ? c->alpha_fn(idx, size, c->icon_ctx) : NULL;
        const gfx_blend_ops_t *ops = al ? ui_blend(ui) : NULL;
        if (!px)       draw_placeholder(g, c, idx, x, y, size);
        else if (ops)  ops->blit_alpha(g, x, y, size, size, px, al, ui_theme(ui)->bg);
        else           gfx_blit(g, x, y, size, size, px);
        return;
    }
    if (path) s_file_opens++;
    if (path && c->blit_fn(g, x, y, path, ui_theme(ui)->bg) == 0) return;
    draw_placeholder(g, c, idx, x, y, size);
}

static void draw_placeholder(gfx_ctx_t *g, const ui_carousel_t *c, int idx,
                             int x, int y, int size)
{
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
    c->blit_fn = duneos_image_blit_dr_over;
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

/* Where the slots sit; the one place the drawing and the dirty rectangles agree. */
typedef struct {
    int sizes[UI_ICON_SIZES];
    int big, radius, gap, cx, cy;
} layout_t;

#define LABEL_GAP 6        /* between the focused icon and its label */

static void layout_of(const ui_carousel_t *c, layout_t *l)
{
#ifdef UI_TEXT_SCALE_FIXED_ONE
    ui_icon_sizes(c->h, l->sizes);
#else
    ui_icon_sizes_scaled(c->h, c->icon_scale, l->sizes);
#endif
    l->big    = l->sizes[0];
    l->radius = (c->radius > 0 && c->radius < UI_ICON_SIZES) ? c->radius : UI_ICON_SIZES - 1;
    l->gap    = l->big / 12 + 2;
    l->cx     = c->x + c->w / 2;
    l->cy     = c->y + c->h * 42 / 100;   /* icon vertical centre */
}

#ifdef DUNEOS_HAVE_TOUCH
static int slot_size(const layout_t *l, int d)
{
    return l->sizes[d < UI_ICON_SIZES ? d : UI_ICON_SIZES - 1];
}

/* Centre of the slot `s` places from the focused one. */
static int slot_x(const layout_t *l, int s)
{
    int d = s < 0 ? -s : s;
    if (d == 0) return l->cx;
    int x = l->big / 2 + l->gap + slot_size(l, d) / 2;
    for (int i = 1; i < d; i++) x += slot_size(l, i) + l->gap;
    return l->cx + (s < 0 ? -x : x);
}

int ui_carousel_pitch(const ui_carousel_t *c)
{
    layout_t l;
    layout_of(c, &l);
    return slot_x(&l, 1) - l.cx;
}

int ui_carousel_hit(const ui_carousel_t *c, int x)
{
    layout_t l;
    layout_of(c, &l);
    int off = x < l.cx ? l.cx - x : x - l.cx;
    int s = 0;
    for (int right = l.big / 2; s < l.radius && 2 * (s + 1) <= c->n && off > right; s++)
        right += l.gap + slot_size(&l, s + 1);
    return x < l.cx ? -s : s;
}

/* Each item between its slot and the one the drag takes it to, farthest first. */
static void draw_dragged(ui_t *ui, const ui_carousel_t *c, const layout_t *l)
{
    int dir = c->drag > 0 ? 1 : -1, off = c->drag * dir, pitch = slot_x(l, 1) - l->cx;
    for (int d = l->radius + 1; d >= 0; d--) {
        if (2 * d > c->n) continue;
        for (int s = -d; s <= d; s += d ? 2 * d : 1) {
            int from = slot_x(l, s);
            draw_at(ui, c, ((c->sel + s) % c->n + c->n) % c->n,
                    from + (slot_x(l, s + dir) - from) * off / pitch, l->cy, slot_size(l, d));
        }
    }
}
#endif

static void draw_items(ui_t *ui, const ui_carousel_t *c)
{
    const ui_theme_t *th = ui_theme(ui);
    uint16_t bg = th->bg;
    if (c->n <= 0) return;

    layout_t l;
    layout_of(c, &l);
#ifdef DUNEOS_HAVE_TOUCH
    if (c->drag) {
        draw_dragged(ui, c, &l);
        ui_label(ui, c->x, l.cy + l.big / 2 + LABEL_GAP, c->w, c->labels[c->sel],
                 UI_ALIGN_CENTER, th->fg, bg);
        return;
    }
#endif
    const int *sizes = l.sizes;
    int big = l.big, radius = l.radius, gap = l.gap, cx = l.cx, cy = l.cy;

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
        draw_at(ui, c, ri, xr + sz / 2, cy, sz); xr += sz + gap;
        draw_at(ui, c, li, xl - sz / 2, cy, sz); xl -= sz + gap;
    }
    draw_at(ui, c, c->sel, cx, cy, big);
    if (c->badge_fn && c->badge_fn(c->sel, c->icon_ctx))
        draw_badge(ui_gfx(ui), cx, cy, big);

    ui_label(ui, c->x, cy + big / 2 + LABEL_GAP, c->w, c->labels[c->sel],
             UI_ALIGN_CENTER, th->fg, bg);
}

static void paint_bg(ui_t *ui, const ui_carousel_t *c, int x, int y, int w, int h)
{
    if (w <= 0 || h <= 0) return;
    if (c->bg_fn) c->bg_fn(ui, x, y, w, h, c->bg_ctx);
    else          gfx_rect(ui_gfx(ui), x, y, w, h, ui_theme(ui)->bg);
}

void ui_carousel_draw(ui_t *ui, const ui_carousel_t *c)
{
    paint_bg(ui, c, c->x, c->y, c->w, c->h);
    draw_items(ui, c);
}

/* The band every slot lives in, across its widest spread, inside the widget. */
static void band_of(const ui_carousel_t *c, const layout_t *l, ui_rect_t *r)
{
    int left = l->cx - l->big / 2, right = l->cx + l->big / 2;
    for (int d = 1; d <= l->radius; d++) {
        left  -= l->sizes[d] + l->gap;
        right += l->sizes[d] + l->gap;
    }
    int x0 = left < c->x ? c->x : left;
    int x1 = right > c->x + c->w ? c->x + c->w : right;
#ifdef DUNEOS_HAVE_TOUCH
    x0 = c->x;              /* a dragged item crosses the screen's edge */
    x1 = c->x + c->w;
#endif
    int y0 = l->cy - l->big / 2 < c->y ? c->y : l->cy - l->big / 2;
    int y1 = l->cy + l->big / 2 > c->y + c->h ? c->y + c->h : l->cy + l->big / 2;
    r->x = x0; r->y = y0; r->w = x1 - x0; r->h = y1 - y0;
}

void ui_carousel_redraw(ui_t *ui, const ui_carousel_t *c)
{
    layout_t l;
    ui_rect_t b;
    layout_of(c, &l);
    band_of(c, &l, &b);
    paint_bg(ui, c, b.x, b.y, b.w, b.h);
    /* A label with no box leaves the old one under the new: wipe it first. */
    if (ui_over(ui)) paint_bg(ui, c, c->x, l.cy + l.big / 2 + LABEL_GAP, c->w, ui_glyph_h(ui));
    draw_items(ui, c);
}

int ui_carousel_dirty(const ui_carousel_t *c, int screen_w, int screen_h, int bar_h,
                      ui_carousel_dirty_t kind, ui_rect_t out[UI_CAROUSEL_DIRTY_MAX])
{
    ui_rect_t *top = &out[kind == UI_CAROUSEL_DIRTY_SCREEN ? 1 : 0];
    ui_rect_t *bottom = &out[2];
    *top = (ui_rect_t){ 0, 0, screen_w, bar_h };
    if (kind == UI_CAROUSEL_DIRTY_TOPBAR) return 1;

    *bottom = (ui_rect_t){ 0, screen_h - bar_h, screen_w, bar_h };
    if (kind == UI_CAROUSEL_DIRTY_SCREEN) {
        out[0] = (ui_rect_t){ c->x, c->y, c->w, c->h };
        return 3;
    }
    layout_t l;
    layout_of(c, &l);
    band_of(c, &l, &out[0]);
    out[1] = (ui_rect_t){ c->x, l.cy + l.big / 2 + LABEL_GAP, c->w,
                          GFX_FONT_H * ui_text_scale(ui_short_side(screen_w, screen_h)) };
    return 3;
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
    s_file_opens++;
    int fd = open(p, O_RDONLY);
    if (fd < 0) return false;
    close(fd);
    return true;
}

#define SD_ICON_FMT    "/sd/share/icons/%s/%d/%s.dr"
#define FLASH_ICON_FMT "/share/icons/%s/%d/%s.dr"
#define PACK_ICON_FMT  "/sd/share/icons/%s/" ICON_PACK_FILE "#%d:%s"
#define GENERIC_ICON   "application"

/* One candidate per answer, in search order: the cache remembers which one
 * answered so a repaint builds the path without probing the card again. A pack
 * candidate's "path" is a pack reference (<duneos/icon_pack.h>). */
enum {
    SRC_PACK_NAMED = 0, SRC_SD_NAMED, SRC_FLASH_NAMED, SRC_PACK_GENERIC, SRC_SD_GENERIC,
    SRC_FLASH_GENERIC, SRC_FLASH_DEFAULT_GENERIC, SRC_NONE,
};
#define CACHE_MISSED 0x80u

static bool src_path(unsigned src, const char *theme, const char *icon_name,
                     int size, char *out, int outsz)
{
    bool named = src <= SRC_FLASH_NAMED;
    const char *name = named ? icon_name : GENERIC_ICON;
    if (src == SRC_FLASH_DEFAULT_GENERIC) theme = UI_THEME_DEFAULT;
    if (src == SRC_PACK_NAMED || src == SRC_PACK_GENERIC)
        return snprintf(out, outsz, PACK_ICON_FMT, theme, size, name) < outsz;
    return snprintf(out, outsz, src == SRC_SD_NAMED || src == SRC_SD_GENERIC ?
                    SD_ICON_FMT : FLASH_ICON_FMT, theme, size, name) < outsz;
}

static unsigned resolve_src(const char *theme, const char *icon_name, int size,
                            ui_exists_fn exists, ui_exists_fn has_pack, bool want,
                            char *out, int outsz)
{
    for (unsigned src = want ? SRC_PACK_NAMED : SRC_PACK_GENERIC; src < SRC_NONE; src++) {
        bool pack = src == SRC_PACK_NAMED || src == SRC_PACK_GENERIC;
        if (!src_path(src, theme, icon_name, size, out, outsz)) continue;
        if (pack ? has_pack && has_pack(out) : exists(out)) return src;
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
    return ui_icon_path_packed(entry, theme, icon_name, size, out, outsz, exists, NULL,
                               missed);
}

bool ui_icon_path_packed(uint8_t *entry, const char *theme, const char *icon_name,
                         int size, char *out, int outsz, ui_exists_fn exists,
                         ui_exists_fn has_pack, bool *missed)
{
    bool want = icon_name && icon_name[0];
    if (*entry == UI_ICON_UNRESOLVED) {
        unsigned src = resolve_src(theme, icon_name, size, exists, has_pack, want, out,
                                   outsz);
        *entry = (uint8_t)(src | (want && src >= SRC_PACK_GENERIC ? CACHE_MISSED : 0));
    }
    unsigned src = *entry & ~CACHE_MISSED;
    if (missed) *missed = (*entry & CACHE_MISSED) != 0;
    if (src == SRC_NONE) return false;
    return src_path(src, theme, icon_name, size, out, outsz);
}

bool ui_icon_path(const char *icon_name, int size, char *out, int outsz,
                  bool *missed)
{
    return ui_icon_path_with(ui_icon_theme(), icon_name, size, out, outsz,
                             file_exists, missed);
}

bool ui_icon_path_theme(uint8_t *entry, const char *icon_name, int size, char *out,
                        int outsz, ui_exists_fn has_pack, bool *missed)
{
    return ui_icon_path_packed(entry, ui_icon_theme(), icon_name, size, out, outsz,
                               file_exists, has_pack, missed);
}
