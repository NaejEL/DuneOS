/*
 * The carousel under a finger, from the shipped ui_carousel.c built with DUNEOS_HAVE_TOUCH:
 * where each icon lands while the row is dragged, and which item a tap falls on.
 */
#include <errno.h>
#include <string.h>

#include "duneos/ui_carousel.h"
#include "duneos/ui_themes.h"
#include "theme_model.h"
#include "duneos/image.h"
#include "tassert.h"

#define W 240
#define H 240
#define BAR 14
#define N 9

static struct { int idx, x, size; } s_seen[16];
static int s_n, s_idx;

void gfx_rect(gfx_ctx_t *c, int x, int y, int w, int h, uint16_t col)
{ (void)c; (void)x; (void)y; (void)w; (void)h; (void)col; }
void gfx_text(gfx_ctx_t *c, int x, int y, const char *s, uint16_t fg, uint16_t bg)
{ (void)c; (void)x; (void)y; (void)s; (void)fg; (void)bg; }
void gfx_blit(gfx_ctx_t *c, int x, int y, int w, int h, const uint16_t *px)
{
    (void)c; (void)y; (void)h; (void)px;
    if (s_n < 16) {
        s_seen[s_n].idx = s_idx; s_seen[s_n].x = x + w / 2; s_seen[s_n].size = w;
        s_n++;
    }
}

gfx_ctx_t *ui_gfx(const ui_t *ui) { (void)ui; return NULL; }
int ui_glyph_h(const ui_t *ui) { (void)ui; return 8; }
const ui_theme_t *ui_theme(const ui_t *ui) { static ui_theme_t th; (void)ui; return &th; }
bool ui_over(const ui_t *ui) { (void)ui; return false; }
const gfx_blend_ops_t *ui_blend(const ui_t *ui) { (void)ui; return NULL; }
static const char *s_label;
void ui_label(ui_t *ui, int x, int y, int w, const char *s, ui_align_t a, uint16_t fg, uint16_t bg)
{ (void)ui; (void)x; (void)y; (void)w; (void)a; (void)fg; (void)bg; s_label = s; }
int duneos_pref_get(const char *k, char *o, size_t n) { (void)k; (void)o; (void)n; return -ENOENT; }
int duneos_pref_set(const char *k, const char *v) { (void)k; (void)v; return -ENODEV; }
int duneos_image_blit_dr_over(gfx_ctx_t *g, int x, int y, const char *p, uint16_t u)
{ (void)g; (void)x; (void)y; (void)p; (void)u; return -1; }

static const char *icon(int idx, int size, void *ctx) { (void)size; (void)ctx; s_idx = idx; return "x"; }
static const uint16_t *pixels(int idx, int size, const char *path, void *ctx)
{ static uint16_t px[1]; (void)idx; (void)size; (void)path; (void)ctx; return px; }

static const char *const k_labels[N] = { "0", "1", "2", "3", "4", "5", "6", "7", "8" };

static void setup(ui_carousel_t *c, int n, int sel)
{
    ui_carousel_init(c, 0, BAR, W, H - 2 * BAR);
    ui_carousel_set_items(c, k_labels, n, icon, NULL);
    c->pixels_fn = pixels;
    c->sel = sel;
}

static int x_of(ui_carousel_t *c, int drag, int idx)
{
    s_n = 0;
    c->drag = drag;
    ui_carousel_draw(NULL, c);
    for (int i = s_n - 1; i >= 0; i--)
        if (s_seen[i].idx == idx) return s_seen[i].x;
    return -1000;
}

int main(void)
{
    ui_carousel_t c;
    setup(&c, N, 4);
    int pitch = ui_carousel_pitch(&c);
    CHECK_INT(x_of(&c, 0, 4), W / 2);
    CHECK_INT(x_of(&c, 0, 5), W / 2 + pitch);

    /* The focused item is exactly under the finger, and its neighbours close up with it. */
    for (int d = -pitch + 1; d < pitch; d++)
        CHECK_INT(x_of(&c, d, 4), W / 2 + d);
    CHECK(x_of(&c, -20, 5) < W / 2 + pitch);
    CHECK_STR(s_label, "4");

    /* Handing the focus over half-way moves no icon by more than a pixel. */
    for (int i = 3; i <= 6; i++) {
        c.sel = 4;
        int before = x_of(&c, -pitch / 2, i);
        c.sel = 5;
        int after = x_of(&c, pitch - pitch / 2, i);
        CHECK(before - after <= 1 && after - before <= 1);
    }

    c.drag = 0;
    CHECK_INT(ui_carousel_hit(&c, W / 2), 0);
    CHECK_INT(ui_carousel_hit(&c, W / 2 + 31), 0);
    CHECK_INT(ui_carousel_hit(&c, W / 2 + pitch), 1);
    CHECK_INT(ui_carousel_hit(&c, W / 2 - pitch), -1);
    CHECK_INT(ui_carousel_hit(&c, 0), -2);
    CHECK_INT(ui_carousel_hit(&c, W - 1), 2);

    setup(&c, 1, 0);                      /* one item: it moves, and is the only one to hit */
    CHECK_INT(x_of(&c, 10, 0), W / 2 + 10);
    CHECK_INT(ui_carousel_hit(&c, 0), 0);
    return t_report("test_ui_carousel_drag");
}
