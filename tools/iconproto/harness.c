/*
 * ICONS-03 host harness: renders the eight category icons with the renderer the
 * device will run (icon_render.c, icon_svg.c, nanosvgrast.h, unchanged) and
 * writes PNGs. Usage: iconproto <output-dir>   (build.py creates the folders).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "icon_data.h"
#include "icon_render.h"
#include "png_out.h"

#define NCAT 8

typedef struct {
    const char *name;
    uint32_t    bg, tile, fg, accent, bar;
    uint32_t    cat[NCAT];
} theme_t;

/* "dark" is ui_theme_default() (sdk/ui/ui.c). "sand" stands in for a landing-site
 * palette: the brand orange (#FBA847) on warm darks; swap the table to taste. */
static const theme_t k_themes[] = {
    { "dark", 0x080A10, 0x0E101A, 0xDCE0E8, 0x245CC8, 0x141828,
      { 0xF0506E, 0x38BDF8, 0xFB923C, 0xA78BFA, 0xFACC15, 0x4ADE80, 0x2DD4BF, 0x94A3B8 } },
    { "sand", 0x1A130E, 0x261B13, 0xF6E7D2, 0xFBA847, 0x32241A,
      { 0xF2705C, 0x6CB4C4, 0xFBA847, 0xB79AD6, 0xE8C547, 0x8FBF7F, 0x5FB8A8, 0xC9B8A0 } },
};
#define NTHEME ((int)(sizeof k_themes / sizeof k_themes[0]))

static const int k_sizes[3] = { 64, 40, 32 };

static const uint8_t k_font[26][7] = {
    {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}, {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E},
    {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}, {0x1E,0x11,0x11,0x11,0x11,0x11,0x1E},
    {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}, {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10},
    {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}, {0x11,0x11,0x11,0x1F,0x11,0x11,0x11},
    {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}, {0x07,0x02,0x02,0x02,0x02,0x12,0x0C},
    {0x11,0x12,0x14,0x18,0x14,0x12,0x11}, {0x10,0x10,0x10,0x10,0x10,0x10,0x1F},
    {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}, {0x11,0x11,0x19,0x15,0x13,0x11,0x11},
    {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}, {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10},
    {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}, {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11},
    {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}, {0x1F,0x04,0x04,0x04,0x04,0x04,0x04},
    {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}, {0x11,0x11,0x11,0x11,0x11,0x0A,0x04},
    {0x11,0x11,0x11,0x15,0x15,0x15,0x0A}, {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11},
    {0x11,0x11,0x0A,0x04,0x04,0x04,0x04}, {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F},
};

static uint8_t s_arena_mem[ICON_ARENA_BYTES];
static size_t  s_high_by_size[3];
static int     s_edges_by_size[3], s_active_by_size[3];
static int     s_failed;

static void stat_size(int size, size_t high, const icon_render_stats_t *st)
{
    int i;
    for (i = 0; i < 3; i++) {
        if (k_sizes[i] != size) continue;
        if (high > s_high_by_size[i]) s_high_by_size[i] = high;
        if (st->edges > s_edges_by_size[i]) s_edges_by_size[i] = st->edges;
        if (st->active > s_active_by_size[i]) s_active_by_size[i] = st->active;
    }
}

static void theme_palette(const theme_t *t, int cat, icon_palette_t *p)
{
    p->bg = t->bg; p->tile = t->tile; p->fg = t->fg; p->accent = t->accent;
    p->border = t->cat[cat]; p->cat = t->cat[cat];
}

static int render_icon(const theme_t *t, int cat, int size, uint16_t *out)
{
    NSVGarena arena;
    icon_palette_t pal;
    icon_svg_diag_t diag;
    icon_render_stats_t st = { 0, 0 };
    int rc;

    theme_palette(t, cat, &pal);
    nsvgArenaInit(&arena, s_arena_mem, sizeof s_arena_mem);
    rc = icon_render_stats(k_icons[cat].svg, size, &pal, out, &arena, &diag, &st);
    if (rc) {
        fprintf(stderr, "render %s %d (%s): %s [%s %s]\n", k_icons[cat].name, size, t->name,
                icon_svg_strerror(rc), diag.element, diag.attr);
        s_failed = 1;
        return rc;
    }
    stat_size(size, arena.high, &st);
    return 0;
}

static void rgb565_to_rgb(uint16_t p, uint8_t *o)
{
    int r = (p >> 11) & 31, g = (p >> 5) & 63, b = p & 31;
    o[0] = (uint8_t)((r << 3) | (r >> 2));
    o[1] = (uint8_t)((g << 2) | (g >> 4));
    o[2] = (uint8_t)((b << 3) | (b >> 2));
}

static int write_fb(const char *path, const uint16_t *fb, int w, int h, int scale)
{
    int x, y, sx, sy, rc;
    uint8_t *rgb = (uint8_t *)malloc((size_t)w * (size_t)h * (size_t)scale * (size_t)scale * 3);
    if (!rgb) return -1;
    for (y = 0; y < h * scale; y++)
        for (x = 0; x < w * scale; x++) {
            sx = x / scale; sy = y / scale;
            rgb565_to_rgb(fb[sy * w + sx], rgb + ((size_t)y * (size_t)(w * scale) + (size_t)x) * 3);
        }
    rc = png_write_rgb(path, w * scale, h * scale, rgb);
    free(rgb);
    if (rc) fprintf(stderr, "cannot write %s\n", path);
    return rc;
}

static void fb_rect(uint16_t *fb, int fw, int fh, int x, int y, int w, int h, uint16_t c)
{
    int i, j;
    for (j = y; j < y + h; j++)
        for (i = x; i < x + w; i++)
            if (i >= 0 && j >= 0 && i < fw && j < fh) fb[j * fw + i] = c;
}

static void fb_text(uint16_t *fb, int fw, int fh, int x, int y, const char *s, int scale, uint16_t c)
{
    for (; *s; s++, x += 6 * scale) {
        int col, row;
        char ch = *s;
        if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 'a' + 'A');
        if (ch < 'A' || ch > 'Z') continue;
        for (row = 0; row < 7; row++)
            for (col = 0; col < 5; col++)
                if (k_font[ch - 'A'][row] & (0x10 >> col))
                    fb_rect(fb, fw, fh, x + col * scale, y + row * scale, scale, scale, c);
    }
}

static int text_width(const char *s, int scale)
{
    return (int)strlen(s) * 6 * scale - scale;
}

static void fb_blit(uint16_t *fb, int fw, int fh, int x, int y, int size, const uint16_t *src)
{
    int i, j;
    for (j = 0; j < size; j++)
        for (i = 0; i < size; i++)
            if (x + i >= 0 && y + j >= 0 && x + i < fw && y + j < fh)
                fb[(y + j) * fw + x + i] = src[j * size + i];
}

static int draw_item(const theme_t *t, uint16_t *fb, int fw, int fh, int cat, int cx, int cy, int size)
{
    uint16_t buf[ICON_MAX_SIZE * ICON_MAX_SIZE];
    if (render_icon(t, cat, size, buf)) return -1;
    fb_blit(fb, fw, fh, cx - size / 2, cy - size / 2, size, buf);
    return 0;
}

/* Same geometry as ui_carousel_draw(): focused icon, then the sides shrinking
 * with depth. The sizes are the three cached ones (64/40/32) instead of the
 * widget's 66% steps, which is what ICONS-02 would render. */
static int carousel(const theme_t *t, const char *panel, int pw, int ph, const char *outdir)
{
    static const int depth_size[3] = { 64, 40, 32 };
    const int bar_h = 14, sel = 2;
    uint16_t *fb = (uint16_t *)malloc((size_t)pw * (size_t)ph * sizeof(uint16_t));
    int ch = ph - bar_h, big = depth_size[0], gap = big / 12 + 2;
    int cx = pw / 2, cy = bar_h + ch * 42 / 100;
    int xl, xr, d, sz, scale, rc = 0;
    char path[512];
    const char *label;

    if (!fb) return -1;
    fb_rect(fb, pw, ph, 0, 0, pw, ph, icon_rgb565(t->bg));
    fb_rect(fb, pw, ph, 0, 0, pw, bar_h, icon_rgb565(t->bar));
    fb_text(fb, pw, ph, 4, 3, "DUNEOS", 1, icon_rgb565(t->fg));

    xl = cx - big / 2 - gap;
    xr = cx + big / 2 + gap;
    for (d = 1; d <= 2; d++) {
        sz = depth_size[d];
        rc |= draw_item(t, fb, pw, ph, (sel + d) % NCAT, xr + sz / 2, cy, sz);
        xr += sz + gap;
        rc |= draw_item(t, fb, pw, ph, (sel - d + NCAT) % NCAT, xl - sz / 2, cy, sz);
        xl -= sz + gap;
    }
    rc |= draw_item(t, fb, pw, ph, sel, cx, cy, big);
    label = k_icons[sel].name;
    fb_text(fb, pw, ph, cx - text_width(label, 2) / 2, cy + big / 2 + 6, label, 2, icon_rgb565(t->fg));

    for (scale = 1; scale <= 4; scale += 3) {
        snprintf(path, sizeof path, "%s/carousel_%s_%s%s.png", outdir, panel, t->name,
                 scale == 1 ? "" : "_x4");
        rc |= write_fb(path, fb, pw, ph, scale);
    }
    free(fb);
    return rc;
}

static int sheet(const theme_t *t, const char *outdir)
{
    const int pad = 6;
    int w = NCAT * (64 + pad) + pad, h = pad, row, c, scale, rc = 0, y;
    uint16_t *fb;
    char path[512];

    for (row = 0; row < 3; row++) h += k_sizes[row] + pad;
    fb = (uint16_t *)malloc((size_t)w * (size_t)h * sizeof(uint16_t));
    if (!fb) return -1;
    fb_rect(fb, w, h, 0, 0, w, h, icon_rgb565(t->bg));
    y = pad;
    for (row = 0; row < 3; row++) {
        for (c = 0; c < NCAT; c++)
            rc |= draw_item(t, fb, w, h, c, pad + c * (64 + pad) + 32, y + k_sizes[row] / 2, k_sizes[row]);
        y += k_sizes[row] + pad;
    }
    for (scale = 1; scale <= 4; scale += 3) {
        snprintf(path, sizeof path, "%s/sheet_%s%s.png", outdir, t->name, scale == 1 ? "" : "_x4");
        rc |= write_fb(path, fb, w, h, scale);
    }
    free(fb);
    return rc;
}

static int singles(const theme_t *t, const char *outdir)
{
    int c, s, scale, rc = 0;
    uint16_t buf[ICON_MAX_SIZE * ICON_MAX_SIZE];
    char path[512];

    for (c = 0; c < NCAT; c++)
        for (s = 0; s < 3; s++) {
            if (render_icon(t, c, k_sizes[s], buf)) { rc = -1; continue; }
            for (scale = 1; scale <= 4; scale += 3) {
                snprintf(path, sizeof path, "%s/icons/%s/%s_%d%s.png", outdir, t->name,
                         k_icons[c].name, k_sizes[s], scale == 1 ? "" : "_x4");
                rc |= write_fb(path, buf, k_sizes[s], k_sizes[s], scale);
            }
        }
    return rc;
}

int main(int argc, char **argv)
{
    int i, rc = 0;

    if (argc != 2) {
        fprintf(stderr, "usage: %s <output-dir>\n", argv[0]);
        return 2;
    }
    for (i = 0; i < NTHEME; i++) {
        rc |= singles(&k_themes[i], argv[1]);
        rc |= sheet(&k_themes[i], argv[1]);
        rc |= carousel(&k_themes[i], "tembed", 320, 170, argv[1]);
        rc |= carousel(&k_themes[i], "cardputer", 240, 135, argv[1]);
    }
    for (i = 0; i < 3; i++)
        printf("size %d: arena high-water %zu B, peak edges %d, peak active edges %d\n",
               k_sizes[i], s_high_by_size[i], s_edges_by_size[i], s_active_by_size[i]);
    printf("64 px render: arena %zu B + output %zu B = %zu B\n", s_high_by_size[0],
           (size_t)64 * 64 * sizeof(uint16_t), s_high_by_size[0] + (size_t)64 * 64 * sizeof(uint16_t));
    return (rc || s_failed) ? 1 : 0;
}
