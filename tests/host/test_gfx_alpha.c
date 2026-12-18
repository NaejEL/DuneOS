/*
 * libgfx blending: the pixel maths of <duneos/gfx_blend.h> and the primitives of the
 * SHIPPED sdk/display/gfx_alpha.c, on a BUFFERED context (something under the pixel)
 * and on a STREAM one (nothing under it: the opaque fallbacks). gfx.c is included
 * with the kernel-facing calls stubbed, as test_gfx_band.c does.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdint.h>
#include <errno.h>

#include "tassert.h"

#define open   t_open
#define ioctl  t_ioctl
#define write  t_write
#define close  t_close

static int  t_open(const char *path, int flags, ...) { (void)path; (void)flags; return -1; }
static int  t_ioctl(int fd, unsigned long req, ...) { (void)fd; (void)req; return 0; }
static long t_write(int fd, const void *buf, unsigned long n) { (void)fd; (void)buf; return (long)n; }
static int  t_close(int fd) { (void)fd; return 0; }

#include "../../sdk/display/gfx.c"
#include "../../sdk/display/gfx_alpha.c"

#define PW 32
#define PH 16

static uint16_t s_panel[PW * PH];
static int s_disp_writes;

static int s_disp_token;
disp_ctx_t *disp_open(void) { return (disp_ctx_t *)&s_disp_token; }
uint16_t disp_width(const disp_ctx_t *c)  { (void)c; return PW; }
uint16_t disp_height(const disp_ctx_t *c) { (void)c; return PH; }
void disp_close(disp_ctx_t *c) { (void)c; }

int disp_fill_area(disp_ctx_t *c, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                   uint16_t color)
{
    (void)c; (void)x; (void)y; (void)w; (void)h; (void)color;
    return -1;
}

void disp_write_area(disp_ctx_t *c, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                     const uint16_t *px)
{
    (void)c;
    s_disp_writes++;
    for (int r = 0; r < h; r++)
        for (int q = 0; q < w; q++) s_panel[(y + r) * PW + x + q] = px[r * w + q];
}

static int abs_i(int v) { return v < 0 ? -v : v; }

static int ch_r(uint16_t c) { return (c >> 11) & 31; }
static int ch_g(uint16_t c) { return (c >> 5) & 63; }
static int ch_b(uint16_t c) { return c & 31; }

/* ---- the maths ---------------------------------------------------------- */

static void test_known_pixels(void)
{
    CHECK_INT(gfx_blend565(0x0000, 0xFFFF, 0), 0x0000);
    CHECK_INT(gfx_blend565(0x0000, 0xFFFF, GFX_ALPHA_MAX), 0xFFFF);
    CHECK_INT(gfx_blend565(0x1234, 0xABCD, 0), 0x1234);
    CHECK_INT(gfx_blend565(0x1234, 0xABCD, GFX_ALPHA_MAX), 0xABCD);
    CHECK_INT(gfx_blend565(0xFFFF, 0xFFFF, 7), 0xFFFF);
    CHECK_INT(gfx_blend565(0x0000, 0x0000, 7), 0x0000);
    CHECK_INT(gfx_blend565(0x0000, 0xFFFF, 8), 0x8430);   /* about half */
    CHECK_INT(gfx_blend565(0x0000, 0xFFFF, 99), 0xFFFF);   /* clamped to opaque */
}

static void test_every_channel_pair_stays_within_two_levels_of_the_exact_mix(void)
{
    /* Two of the 32 levels of a channel (6 %): the weights are 0..32 for 0..15 and
     * the shift truncates. Green has twice the levels, so twice the tolerance. */
    static const int levels[] = { 0, 1, 7, 16, 30, 31 };
    int worst_rb = 0, worst_g = 0;
    for (unsigned a = 0; a <= GFX_ALPHA_MAX; a++)
        for (unsigned i = 0; i < sizeof levels / sizeof levels[0]; i++)
            for (unsigned j = 0; j < sizeof levels / sizeof levels[0]; j++) {
                int di = levels[i], sj = levels[j];
                uint16_t d = (uint16_t)(di << 11 | (di * 2) << 5 | di);
                uint16_t s = (uint16_t)(sj << 11 | (sj * 2) << 5 | sj);
                uint16_t o = gfx_blend565(d, s, a);
                double exact = di + (sj - di) * (double)a / GFX_ALPHA_MAX;
                int er = abs_i(ch_r(o) - (int)(exact + 0.5));
                int eb = abs_i(ch_b(o) - (int)(exact + 0.5));
                int eg = abs_i(ch_g(o) - (int)(exact * 2 + 0.5));
                if (er > worst_rb) worst_rb = er;
                if (eb > worst_rb) worst_rb = eb;
                if (eg > worst_g) worst_g = eg;
                int lo = di < sj ? di : sj, hi = di < sj ? sj : di;   /* never outside the inputs */
                CHECK(ch_r(o) >= lo && ch_r(o) <= hi && ch_b(o) >= lo && ch_b(o) <= hi);
            }
    CHECK(worst_rb <= 2);
    CHECK(worst_g <= 4);
}

static void test_the_weight_is_monotonic_and_pinned_at_both_ends(void)
{
    CHECK_INT(gfx_blend_weight(0), 0);
    CHECK_INT(gfx_blend_weight(GFX_ALPHA_MAX), 32);
    for (unsigned a = 1; a <= GFX_ALPHA_MAX; a++)
        CHECK(gfx_blend_weight(a) > gfx_blend_weight(a - 1));
}

static void test_alpha_nibbles_and_percentages(void)
{
    const uint8_t row[2] = { 0x2F, 0x01 };
    CHECK_INT(gfx_alpha_at(row, 0), 15);
    CHECK_INT(gfx_alpha_at(row, 1), 2);
    CHECK_INT(gfx_alpha_at(row, 2), 1);
    CHECK_INT(gfx_alpha_at(row, 3), 0);
    CHECK_INT(GFX_ALPHA_STRIDE(5), 3);
    CHECK_INT(GFX_ALPHA_STRIDE(64), 32);
    CHECK_INT(gfx_alpha_from_percent(0), 0);
    CHECK_INT(gfx_alpha_from_percent(100), 15);
    CHECK_INT(gfx_alpha_from_percent(50), 8);
    CHECK_INT(gfx_alpha_from_percent(70), 11);
    CHECK_INT(gfx_alpha_from_percent(250), 15);
}

/* ---- the primitives ----------------------------------------------------- */

static uint16_t pixel(gfx_ctx_t *g, int x, int y) { return g->buf[y * g->width + x]; }

static gfx_ctx_t *buffered(uint16_t fill)
{
    gfx_ctx_t *g = gfx_canvas_new(PW, PH);
    CHECK(g != NULL);
    gfx_fill(g, fill);
    return g;
}

static void test_can_blend_follows_whether_something_is_under_the_pixel(void)
{
    gfx_ctx_t *g = buffered(0);
    CHECK(gfx_can_blend(g));
    gfx_canvas_free(g);

    gfx_ctx_t *s = gfx_open_mode(GFX_MODE_STREAM);
    CHECK(s != NULL);
    CHECK(!gfx_can_blend(s));
    gfx_close(s);

    gfx_ctx_t *b = gfx_open_mode(GFX_MODE_BANDED);
    CHECK(b != NULL);
    CHECK(!gfx_can_blend(b));          /* outside gfx_frame: STREAM */
    gfx_close(b);
    CHECK(!gfx_can_blend(NULL));
}

static void test_blit_alpha_blends_over_the_back_buffer(void)
{
    gfx_ctx_t *g = buffered(0x0000);
    const uint16_t px[4] = { 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF };
    /* alpha 0, 15, 8, 15 in a 4x1 image: nibbles low first */
    const uint8_t al[2] = { 0xF0, 0xF8 };
    gfx_blit_alpha(g, 3, 2, 4, 1, px, al, 0x1234);
    CHECK_INT(pixel(g, 3, 2), 0x0000);
    CHECK_INT(pixel(g, 4, 2), 0xFFFF);
    CHECK_INT(pixel(g, 5, 2), 0x8430);
    CHECK_INT(pixel(g, 6, 2), 0xFFFF);
    CHECK_INT(pixel(g, 7, 2), 0x0000);   /* untouched beside it */
    CHECK_INT(pixel(g, 3, 3), 0x0000);
    gfx_canvas_free(g);
}

static void test_blit_alpha_clips_at_the_edges(void)
{
    gfx_ctx_t *g = buffered(0x0000);
    uint16_t px[3 * 2];
    for (int i = 0; i < 6; i++) px[i] = 0xFFFF;
    const uint8_t al[2 * 2] = { 0xFF, 0x0F, 0xFF, 0x0F };   /* all opaque, 3 wide: stride 2 */
    gfx_blit_alpha(g, PW - 2, PH - 1, 3, 2, px, al, 0);
    CHECK_INT(pixel(g, PW - 2, PH - 1), 0xFFFF);
    CHECK_INT(pixel(g, PW - 1, PH - 1), 0xFFFF);
    gfx_blit_alpha(g, -2, -1, 3, 2, px, al, 0);
    CHECK_INT(pixel(g, 0, 0), 0xFFFF);
    CHECK_INT(pixel(g, 1, 0), 0x0000);
    gfx_canvas_free(g);
}

static void test_blit_alpha_on_a_stream_context_lays_the_image_over_the_colour(void)
{
    memset(s_panel, 0, sizeof s_panel);
    gfx_ctx_t *s = gfx_open_mode(GFX_MODE_STREAM);
    const uint16_t px[3] = { 0xF800, 0xF800, 0xF800 };
    const uint8_t al[2] = { 0xF0, 0x08 };   /* 0, 15, 8 */
    s_disp_writes = 0;
    gfx_blit_alpha(s, 5, 4, 3, 1, px, al, 0x001F);
    CHECK(s_disp_writes > 0);
    CHECK_INT(s_panel[4 * PW + 5], 0x001F);                 /* transparent: the colour under */
    CHECK_INT(s_panel[4 * PW + 6], 0xF800);                 /* opaque: the image */
    CHECK_INT(s_panel[4 * PW + 7], gfx_blend565(0x001F, 0xF800, 8));
    gfx_close(s);
}

static void test_rect_alpha(void)
{
    gfx_ctx_t *g = buffered(0xFFFF);
    gfx_rect_alpha(g, 2, 2, 4, 2, 0x0000, 8);
    CHECK_INT(pixel(g, 2, 2), gfx_blend565(0xFFFF, 0x0000, 8));
    CHECK_INT(pixel(g, 5, 3), gfx_blend565(0xFFFF, 0x0000, 8));
    CHECK_INT(pixel(g, 6, 3), 0xFFFF);
    CHECK_INT(pixel(g, 2, 4), 0xFFFF);
    gfx_rect_alpha(g, 2, 2, 4, 2, 0x0000, GFX_ALPHA_MAX);
    CHECK_INT(pixel(g, 3, 3), 0x0000);
    gfx_rect_alpha(g, -5, -5, 7, 7, 0x1111, GFX_ALPHA_MAX);   /* clipped */
    CHECK_INT(pixel(g, 0, 0), 0x1111);
    CHECK_INT(pixel(g, 1, 1), 0x1111);
    CHECK_INT(pixel(g, 2, 2), 0x0000);
    gfx_canvas_free(g);

    memset(s_panel, 0, sizeof s_panel);
    gfx_ctx_t *s = gfx_open_mode(GFX_MODE_STREAM);
    gfx_rect_alpha(s, 1, 1, 2, 1, 0x07E0, 4);
    CHECK_INT(s_panel[1 * PW + 1], 0x07E0);                 /* no alpha without a buffer */
    gfx_close(s);
}

static int count_not(gfx_ctx_t *g, uint16_t v, int x0, int y0, int w, int h)
{
    int n = 0;
    for (int y = y0; y < y0 + h; y++)
        for (int x = x0; x < x0 + w; x++)
            if (pixel(g, x, y) != v) n++;
    return n;
}

static void test_text_over_has_no_box_and_a_one_pixel_shadow(void)
{
    const uint16_t BG = 0x2104, FG = 0xFFFF, SH = 0x0000;
    gfx_ctx_t *g = buffered(BG);
    gfx_text_over(g, 4, 3, "I", FG, SH);

    int fg = 0, sh = 0;
    const uint8_t *glyph = font8x8_basic['I' - ' '];
    for (int r = 0; r < GFX_FONT_H; r++)
        for (int c = 0; c < GFX_FONT_W; c++) {
            bool on = (glyph[r] >> c) & 1;
            uint16_t at = pixel(g, 4 + c, 3 + r);
            if (on) { CHECK_INT(at, FG); fg++; }
            bool shadow_cell = r > 0 && c > 0 && ((glyph[r - 1] >> (c - 1)) & 1);
            if (!on && shadow_cell) { CHECK_INT(at, SH); sh++; }
            if (!on && !shadow_cell) CHECK_INT(at, BG);   /* no box */
        }
    CHECK(fg > 0 && sh > 0);
    CHECK(count_not(g, BG, 0, 0, PW, PH) == fg + sh);
    /* the text clips at the edge of the buffer */
    gfx_text_over(g, PW - 3, PH - 3, "WW", FG, SH);
    gfx_canvas_free(g);
}

static void test_text_over_on_a_stream_context_is_the_boxed_text(void)
{
    memset(s_panel, 0x5A, sizeof s_panel);
    gfx_ctx_t *s = gfx_open_mode(GFX_MODE_STREAM);
    gfx_text_over(s, 0, 0, "I", 0xFFFF, 0x1111);
    /* the cell is `shadow` where the glyph is clear: gfx_text's box */
    CHECK_INT(s_panel[0], 0x1111);
    gfx_close(s);
}

struct seen { int ok; };
static void scene(gfx_ctx_t *g, void *u);

static void test_a_band_blends_inside_a_frame(void)
{
    gfx_ctx_t *b = gfx_open_mode(GFX_MODE_BANDED);
    CHECK(b != NULL);
    memset(s_panel, 0, sizeof s_panel);
    struct seen seen = { 0 };
    gfx_frame(b, scene, &seen);
    CHECK_INT(seen.ok, 1);
    CHECK_INT(s_panel[0], gfx_blend565(0xFFFF, 0x0000, 8));
    CHECK_INT(s_panel[(PH - 1) * PW + PW - 1], gfx_blend565(0xFFFF, 0x0000, 8));
    gfx_close(b);
}

static void scene(gfx_ctx_t *g, void *u)
{
    gfx_fill(g, 0xFFFF);
    if (gfx_can_blend(g)) ((struct seen *)u)->ok = 1;
    gfx_rect_alpha(g, 0, 0, PW, PH, 0x0000, 8);
}

static void test_the_ops_table_points_at_the_primitives(void)
{
    CHECK(gfx_blend_ops.can_blend == gfx_can_blend);
    CHECK(gfx_blend_ops.blit_alpha == gfx_blit_alpha);
    CHECK(gfx_blend_ops.rect_alpha == gfx_rect_alpha);
    CHECK(gfx_blend_ops.text_over == gfx_text_over);
}

int main(void)
{
    test_known_pixels();
    test_every_channel_pair_stays_within_two_levels_of_the_exact_mix();
    test_the_weight_is_monotonic_and_pinned_at_both_ends();
    test_alpha_nibbles_and_percentages();
    test_can_blend_follows_whether_something_is_under_the_pixel();
    test_blit_alpha_blends_over_the_back_buffer();
    test_blit_alpha_clips_at_the_edges();
    test_blit_alpha_on_a_stream_context_lays_the_image_over_the_colour();
    test_rect_alpha();
    test_text_over_has_no_box_and_a_one_pixel_shadow();
    test_text_over_on_a_stream_context_is_the_boxed_text();
    test_a_band_blends_inside_a_frame();
    test_the_ops_table_points_at_the_primitives();
    return t_report("test_gfx_alpha");
}
