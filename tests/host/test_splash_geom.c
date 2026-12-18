/*
 * SPLASH-01: the procedural mark's centring/scaling geometry, compiled from the
 * SHIPPED apps/user/splash/splash.c. The source guards everything below the
 * geometry helper behind SPLASH_GEOM_TEST_ONLY, so defining it and #including
 * the file pulls in splash_mark_geom() and nothing else — no gfx.h, no libdune,
 * no ESP-IDF. -Wall -Wextra -Werror is the gate that keeps that helper pure
 * integer arithmetic: a display or fd dependency creeping into it breaks this
 * build before it reaches a board.
 *
 * AC6 remains the authority on appearance; this proves the invariant a host can
 * prove — the mark's bounding box stays square, centred and fully inside the
 * panel, and the sun disc stays inside the D bowl — on the shipped panels:
 * CardPuter 240x135, T-Embed 320x170 and the Guition's 480x800 portrait (and the same
 * panel turned, 800x480).
 *
 * It also runs the gradient and the procedural mark against a fake canvas as wide as
 * the 800 px side of that last panel, held either way: every column of the gradient is painted, the mark is drawn whole
 * even where its box is wider than a row piece, and no blit is wider than a piece.
 */
#define SPLASH_GEOM_TEST_ONLY
#include "../../apps/user/splash/splash.c"

#include "tassert.h"

#include <stdlib.h>

typedef struct {
    const char *name;
    int w, h;
} panel_t;

static const panel_t panels[] = {
    { "cardputer-240x135", 240, 135 },
    { "tembed-320x170",    320, 170 },
    { "guition-480x800",   480, 800 },
    { "guition-800x480",   800, 480 },
};

#define STRIDE 800
#define ROWS   800

static int CW = 800, CH = 480;

static uint16_t s_canvas[STRIDE * ROWS];
static uint8_t  s_touched[STRIDE * ROWS];
static int      s_widest_blit, s_out_of_canvas;

void gfx_blit(gfx_ctx_t *ctx, int x, int y, int w, int h, const uint16_t *px)
{
    (void)ctx;
    if (w > s_widest_blit) s_widest_blit = w;
    for (int r = 0; r < h; r++)
        for (int q = 0; q < w; q++) {
            if (x + q < 0 || x + q >= CW || y + r < 0 || y + r >= CH) { s_out_of_canvas++; continue; }
            s_canvas[(y + r) * STRIDE + x + q] = px[r * w + q];
            s_touched[(y + r) * STRIDE + x + q] = 1;
        }
}

void gfx_fill(gfx_ctx_t *ctx, uint16_t color)
{
    (void)ctx;
    for (int y = 0; y < CH; y++)
        for (int x = 0; x < CW; x++) { s_canvas[y * STRIDE + x] = color; s_touched[y * STRIDE + x] = 1; }
}

static void clear_canvas(void)
{
    memset(s_canvas, 0, sizeof s_canvas);
    memset(s_touched, 0, sizeof s_touched);
    s_widest_blit = s_out_of_canvas = 0;
}

static void check_gradient_fills_the_screen(void)
{
    clear_canvas();
    fill_gradient(NULL, CW, CH, 12, 16, 30, 22, 28, 48);
    CHECK_INT(s_out_of_canvas, 0);
    CHECK(s_widest_blit <= GFX_ROW_PIECE_PX);
    int missing = 0;
    for (int y = 0; y < CH; y++)
        for (int x = 0; x < CW; x++)
            if (!s_touched[y * STRIDE + x] || s_canvas[y * STRIDE + x] != s_canvas[y * STRIDE]) missing++;
    CHECK_INT(missing, 0);                         /* every column, one colour a row */
    CHECK(s_canvas[0] != s_canvas[(CH - 1) * STRIDE]); /* and it is a gradient */
    CHECK_INT(s_canvas[(CH - 1) * STRIDE + CW - 1], s_canvas[(CH - 1) * STRIDE]);
}

static void check_mark_is_drawn_whole(void)
{
    clear_canvas();
    draw_procedural(NULL, CW, CH);
    CHECK_INT(s_out_of_canvas, 0);
    CHECK(s_widest_blit <= GFX_ROW_PIECE_PX);

    splash_mark_t m;
    splash_mark_geom(CW, CH, &m);
    CHECK(m.bw > GFX_ROW_PIECE_PX);                /* the case the old code skipped */
    const uint16_t bg = GFX_RGB(12, 10, 14);
    int ink_left = 0, ink_right = 0, ink_outside = 0;
    for (int y = 0; y < CH; y++)
        for (int x = 0; x < CW; x++) {
            bool inside = x >= m.ox && x < m.ox + m.bw && y >= m.oy && y < m.oy + m.bh;
            if (s_canvas[y * STRIDE + x] != bg) {
                if (!inside) ink_outside++;
                else if (x < m.ox + GFX_ROW_PIECE_PX) ink_left++;
                else ink_right++;
            }
        }
    CHECK_INT(ink_outside, 0);
    CHECK(ink_left > 0);
    CHECK(ink_right > 0);                          /* the bowl past the first piece */
    CHECK_INT(s_canvas[m.oy * STRIDE + m.ox + 1] != bg, 1);
}

static void check_panel(const panel_t *p)
{
    splash_mark_t m;
    splash_mark_geom(p->w, p->h, &m);

    /* Square mark sized from the shorter axis at 72%. */
    CHECK(m.bw == m.bh);
    int m_min = (p->w < p->h) ? p->w : p->h;
    CHECK_INT(m.bw, (m_min * 72) / 100);

    /* Bounding box fully inside the panel — never clips off any edge. */
    CHECK(m.ox >= 0);
    CHECK(m.oy >= 0);
    CHECK(m.ox + m.bw <= p->w);
    CHECK(m.oy + m.bh <= p->h);

    /* Centred: opposite margins equal to within one pixel (integer rounding). */
    int left   = m.ox;
    int right  = p->w - (m.ox + m.bw);
    int top    = m.oy;
    int bottom = p->h - (m.oy + m.bh);
    CHECK(abs(left - right) <= 1);
    CHECK(abs(top - bottom) <= 1);

    /* Derived dimensions stay well-formed. */
    CHECK(m.stroke >= 3);
    CHECK(m.r_in >= 1);
    CHECK(m.r_in < m.r_out);
    CHECK(m.sun_r >= 1);
    CHECK(m.hole_left < m.hole_right);

    /* Sun disc inside the D bowl counter, horizontally and vertically. */
    CHECK(m.sun_cx - m.sun_r >= m.hole_left);
    CHECK(m.sun_cx + m.sun_r <= m.hole_right);
    CHECK(m.sun_cy - m.sun_r >= m.cy - m.r_in);
    CHECK(m.sun_cy + m.sun_r <= m.cy + m.r_in);

    /* Sun disc inside the panel too. */
    CHECK(m.sun_cx - m.sun_r >= 0);
    CHECK(m.sun_cx + m.sun_r < p->w);
    CHECK(m.sun_cy - m.sun_r >= 0);
    CHECK(m.sun_cy + m.sun_r < p->h);

    /* Dune crest rides inside the bowl, not off the bottom of the panel. */
    CHECK(m.dune_amp >= 0);
    CHECK(m.dune_top <= m.cy + m.r_in);
    CHECK(m.dune_top - m.dune_amp >= 0);
}

int main(void)
{
    for (size_t i = 0; i < sizeof(panels) / sizeof(panels[0]); i++)
        check_panel(&panels[i]);

    for (size_t i = 0; i < sizeof(panels) / sizeof(panels[0]); i++) {
        if (panels[i].w < 480) continue;
        CW = panels[i].w;
        CH = panels[i].h;
        check_gradient_fills_the_screen();
        check_mark_is_drawn_whole();
    }

    return t_report("test_splash_geom");
}
