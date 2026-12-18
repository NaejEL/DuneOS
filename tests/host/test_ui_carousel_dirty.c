/*
 * sdk/ui — the carousel's partial repaint (TEMBED-UI-02), from the shipped
 * ui_carousel.c and ui_themes.c with gfx and ui stubbed onto host canvases.
 *
 * Covered, for the T-Embed's 320x170 and the CardPuter's 240x135 panels with the
 * launcher's bar height: the rectangles of a selection move, of a screen change
 * and of a status-bar poll; that every pixel which differs between two frames lies
 * inside the move's rectangles; and that repainting only the band over the last
 * frame gives exactly the next frame, over a flat and over a picture background.
 */

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "duneos/ui_carousel.h"
#include "duneos/ui_themes.h"
#include "theme_model.h"
#include "duneos/image.h"
#include "tassert.h"

#define W_MAX   320
#define H_MAX   170
#define PAD     3
#define GLYPH   8
#define BG      0x0A0B

static uint16_t s_cv[W_MAX * H_MAX];
static int      s_sw, s_sh;

static void put(int x, int y, uint16_t v)
{
    if (x >= 0 && y >= 0 && x < s_sw && y < s_sh) s_cv[y * s_sw + x] = v;
}

void gfx_rect(gfx_ctx_t *c, int x, int y, int w, int h, uint16_t col)
{
    (void)c;
    for (int r = y; r < y + h; r++)
        for (int q = x; q < x + w; q++) put(q, r, col);
}

void gfx_text(gfx_ctx_t *c, int x, int y, const char *s, uint16_t fg, uint16_t bg)
{
    (void)c;
    for (int i = 0; s[i]; i++)
        for (int r = 0; r < GLYPH; r++)
            for (int q = 0; q < GLYPH; q++)
                put(x + i * GLYPH + q, y + r,
                    (q ^ r) & 1 ? (uint16_t)(fg + (unsigned char)s[i]) : bg);
}

void gfx_blit(gfx_ctx_t *c, int x, int y, int w, int h, const uint16_t *px)
{
    (void)c;
    for (int r = 0; r < h; r++)
        for (int q = 0; q < w; q++) put(x + q, y + r, px[r * w + q]);
}

gfx_ctx_t *ui_gfx(const ui_t *ui) { (void)ui; return NULL; }
int ui_glyph_h(const ui_t *ui) { (void)ui; return GLYPH; }

const ui_theme_t *ui_theme(const ui_t *ui)
{
    static ui_theme_t th = { .bg = BG, .fg = 0x7FFF, .bar_bg = 0x0123, .pad = PAD };
    (void)ui;
    return &th;
}

/* Whether widgets show a picture through: a label then draws no box. */
static bool s_over;
bool ui_over(const ui_t *ui) { (void)ui; return s_over; }
const gfx_blend_ops_t *ui_blend(const ui_t *ui) { (void)ui; return NULL; }

void ui_label(ui_t *ui, int x, int y, int w, const char *s, ui_align_t a,
              uint16_t fg, uint16_t bg)
{
    (void)ui; (void)a;
    int tx = x + (w - (int)strlen(s) * GLYPH) / 2;
    if (!s_over) {
        gfx_rect(NULL, x, y, w, GLYPH, bg);
        gfx_text(NULL, tx, y, s, fg, bg);
        return;
    }
    for (int i = 0; s[i]; i++)
        for (int r = 0; r < GLYPH; r++)
            for (int q = 0; q < GLYPH; q++)
                if ((q ^ r) & 1) put(tx + i * GLYPH + q, y + r, (uint16_t)(fg + (unsigned char)s[i]));
}

int duneos_pref_get(const char *key, char *out, size_t outsz)
{ (void)key; (void)out; (void)outsz; return -ENOENT; }
int duneos_pref_set(const char *key, const char *value)
{ (void)key; (void)value; return -ENODEV; }
int duneos_image_load_dr(const char *p, duneos_image_t *o)
{ (void)p; (void)o; return -1; }
void duneos_image_free(duneos_image_t *i) { (void)i; }
static int s_blit_dr_calls;
int duneos_image_blit_dr_over(gfx_ctx_t *g, int x, int y, const char *path, uint16_t under)
{ (void)g; (void)x; (void)y; (void)path; (void)under; s_blit_dr_calls++; return -1; }

/* A picture background, so a band left unrestored shows. */
static void picture(ui_t *ui, int x, int y, int w, int h, void *ctx)
{
    (void)ui; (void)ctx;
    for (int r = y; r < y + h; r++)
        for (int q = x; q < x + w; q++) put(q, r, (uint16_t)(0x2000 + ((q * 7 + r * 13) & 0xFF)));
}

static const char *const k_labels[] = {
    "Alpha", "Bravo", "Charlie", "Delta", "Echo", "Foxtrot", "Golf", "Hotel",
};
#define N_LABELS ((int)(sizeof k_labels / sizeof k_labels[0]))

static const struct { int w, h; } k_panels[] = { { 320, 170 }, { 240, 135 } };

#define BAR_H (GLYPH + 2 * PAD)

static void setup(ui_carousel_t *c, int panel, int n, bool with_picture)
{
    s_sw = k_panels[panel].w;
    s_sh = k_panels[panel].h;
    ui_carousel_init(c, 0, BAR_H, s_sw, s_sh - 2 * BAR_H);
    ui_carousel_set_items(c, k_labels, n, NULL, NULL);
    if (with_picture) c->bg_fn = picture;
}

static long area(const ui_rect_t *r, int n)
{
    long a = 0;
    for (int i = 0; i < n; i++) a += (long)r[i].w * r[i].h;
    return a;
}

static bool inside(const ui_rect_t *r, int n, int x, int y)
{
    for (int i = 0; i < n; i++)
        if (x >= r[i].x && x < r[i].x + r[i].w && y >= r[i].y && y < r[i].y + r[i].h)
            return true;
    return false;
}

static void test_a_move_repaints_less_than_the_screen(void)
{
    for (int p = 0; p < 2; p++) {
        ui_carousel_t c;
        setup(&c, p, N_LABELS, false);
        ui_rect_t r[UI_CAROUSEL_DIRTY_MAX];
        int n = ui_carousel_dirty(&c, s_sw, s_sh, BAR_H, UI_CAROUSEL_DIRTY_MOVE, r);
        CHECK_INT(n, 3);
        CHECK(area(r, n) > 0);
        CHECK(area(r, n) < (long)s_sw * s_sh);
        CHECK_INT(r[2].x, 0);                      /* the bottom bar, whole width */
        CHECK_INT(r[2].y, s_sh - BAR_H);
        CHECK_INT(r[2].w, s_sw);
        CHECK_INT(r[2].h, BAR_H);
        CHECK(r[0].y >= c.y && r[0].y + r[0].h <= c.y + c.h);   /* band inside the widget */
        CHECK(r[0].x >= 0 && r[0].x + r[0].w <= s_sw);
        CHECK(r[1].y >= r[0].y + r[0].h);          /* label under the icons */
        CHECK(r[1].y + r[1].h <= c.y + c.h);
    }
}

static uint16_t s_icon_px[64 * 64];

static const char *always_a_path(int idx, int size, void *ctx)
{ (void)idx; (void)size; (void)ctx; return "/icon.dr"; }

/* Every third picture is unusable: the cache answers NULL. */
static const uint16_t *every_third_is_bad(int idx, int size, const char *path, void *ctx)
{ (void)size; (void)path; (void)ctx; return idx % 3 == 0 ? NULL : s_icon_px; }

static void test_with_a_pixel_source_no_frame_opens_a_file(void)
{
    for (int p = 0; p < 2; p++) {
        ui_carousel_t c;
        setup(&c, p, N_LABELS, true);
        c.icon_fn = always_a_path;
        c.pixels_fn = every_third_is_bad;
        s_blit_dr_calls = 0;
        unsigned before = ui_carousel_file_opens();
        for (int pass = 0; pass < 3; pass++)
            for (int sel = 0; sel < N_LABELS; sel++) {
                c.sel = sel;
                ui_carousel_draw(NULL, &c);
                ui_carousel_redraw(NULL, &c);
            }
        CHECK_INT(s_blit_dr_calls, 0);
        CHECK_INT(ui_carousel_file_opens() - before, 0);
    }
}

static void test_every_changed_pixel_is_inside_the_move_rectangles(void)
{
    static uint16_t before[W_MAX * H_MAX];
    /* The second pass is a label with no box over a picture: the old label has to
     * be wiped by the repaint, not by the label's own fill. */
    for (int p = 0; p < 2; p++)
        for (int pic = 0; pic < 3; pic++)
            for (int n_items = 2; n_items <= N_LABELS; n_items += 3)
                for (int sel = 0; sel < n_items; sel++)
                    for (int step = -1; step <= 1; step += 2) {
                        ui_carousel_t c;
                        s_over = pic == 2;
                        setup(&c, p, n_items, pic != 0);
                        ui_rect_t r[UI_CAROUSEL_DIRTY_MAX];
                        int nr = ui_carousel_dirty(&c, s_sw, s_sh, BAR_H,
                                                   UI_CAROUSEL_DIRTY_MOVE, r);

                        memset(s_cv, 0, sizeof s_cv);
                        c.sel = sel;
                        ui_carousel_draw(NULL, &c);
                        memcpy(before, s_cv, sizeof s_cv);

                        c.sel = (sel + step + n_items) % n_items;
                        memset(s_cv, 0, sizeof s_cv);
                        ui_carousel_draw(NULL, &c);
                        int outside = 0, changed = 0;
                        for (int y = 0; y < s_sh; y++)
                            for (int x = 0; x < s_sw; x++) {
                                if (before[y * s_sw + x] == s_cv[y * s_sw + x]) continue;
                                changed++;
                                if (!inside(r, nr, x, y)) outside++;
                            }
                        CHECK(changed > 0);
                        CHECK_INT(outside, 0);

                        static uint16_t full[W_MAX * H_MAX];
                        memcpy(full, s_cv, sizeof s_cv);
                        memcpy(s_cv, before, sizeof s_cv);
                        ui_carousel_redraw(NULL, &c);
                        CHECK(memcmp(full, s_cv, sizeof s_cv) == 0);
                        s_over = false;
                    }
}

static void test_a_screen_change_is_the_widget_and_both_bars(void)
{
    for (int p = 0; p < 2; p++) {
        ui_carousel_t c;
        setup(&c, p, N_LABELS, false);
        ui_rect_t r[UI_CAROUSEL_DIRTY_MAX];
        CHECK_INT(ui_carousel_dirty(&c, s_sw, s_sh, BAR_H, UI_CAROUSEL_DIRTY_SCREEN, r), 3);
        CHECK_INT(r[0].x, c.x);
        CHECK_INT(r[0].y, c.y);
        CHECK_INT(r[0].w, c.w);
        CHECK_INT(r[0].h, c.h);
        CHECK_INT(r[1].y, 0);
        CHECK_INT(r[1].h, BAR_H);
        CHECK_INT(r[1].w, s_sw);
        CHECK_INT(r[2].y, s_sh - BAR_H);
        CHECK_INT(r[2].h, BAR_H);
        CHECK_INT(area(r, 3), (long)s_sw * s_sh);   /* they tile the screen */
    }
}

static void test_a_status_bar_poll_is_the_top_bar_only(void)
{
    for (int p = 0; p < 2; p++) {
        ui_carousel_t c;
        setup(&c, p, N_LABELS, false);
        ui_rect_t r[UI_CAROUSEL_DIRTY_MAX];
        CHECK_INT(ui_carousel_dirty(&c, s_sw, s_sh, BAR_H, UI_CAROUSEL_DIRTY_TOPBAR, r), 1);
        CHECK_INT(r[0].x, 0);
        CHECK_INT(r[0].y, 0);
        CHECK_INT(r[0].w, s_sw);
        CHECK_INT(r[0].h, BAR_H);
    }
}

int main(void)
{
    theme_model_use_table();
    test_a_move_repaints_less_than_the_screen();
    test_with_a_pixel_source_no_frame_opens_a_file();
    test_every_changed_pixel_is_inside_the_move_rectangles();
    test_a_screen_change_is_the_widget_and_both_bars();
    test_a_status_bar_poll_is_the_top_bar_only();
    return t_report("test_ui_carousel_dirty");
}
