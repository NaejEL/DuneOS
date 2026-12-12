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
 * panel, and the sun disc stays inside the D bowl — on both shipped panels:
 * CardPuter 240x135 and T-Embed 320x170.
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
};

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

    return t_report("test_splash_geom");
}
