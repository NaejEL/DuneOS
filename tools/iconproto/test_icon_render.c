/* ICONS-03: tile, border and glyph pixels, from the SHIPPED tools/iconproto sources. */

#include <stdio.h>
#include <string.h>

#include "tassert.h"
#include "icon_data.h"
#include "icon_math.h"
#include "icon_render.h"

#define MAXPX (ICON_MAX_SIZE * ICON_MAX_SIZE)

static uint8_t s_mem[ICON_ARENA_BYTES];

static const icon_palette_t k_pal = {
    .bg = 0x112233, .tile = 0x203040, .border = 0xE04040,
    .fg = 0x40E040, .accent = 0x4040E0, .cat = 0xE0E040,
};

static int render(const char *svg, int size, uint16_t *out, size_t *high)
{
    NSVGarena arena;
    icon_svg_diag_t dg;
    int rc;
    nsvgArenaInit(&arena, s_mem, sizeof s_mem);
    rc = icon_render(svg, size, &k_pal, out, &arena, &dg);
    if (high) *high = arena.high;
    return rc;
}

static int is_base(uint16_t p)
{
    return p == icon_rgb565(k_pal.bg) || p == icon_rgb565(k_pal.tile) || p == icon_rgb565(k_pal.border)
           || p == icon_rgb565(k_pal.fg) || p == icon_rgb565(k_pal.accent) || p == icon_rgb565(k_pal.cat);
}

static int in_corner(int x, int y, int size)
{
    int r = size / 8 < 3 ? 3 : size / 8;
    return (x < r || x >= size - r) && (y < r || y >= size - r);
}

static const char k_square[] =
    "<svg viewBox=\"0 0 24 24\"><path fill=\"fg\" d=\"M6 6H18V18H6Z\"/></svg>";

static void test_square_edges_have_no_intermediate_colour(void)
{
    static const int sizes[] = { 32, 40, 64 };
    uint16_t px[MAXPX];
    int i;

    for (i = 0; i < 3; i++) {
        int size = sizes[i], g = icon_glyph_px(size), s = g / 24;
        int ox = ICON_BORDER_PX + (size - 2 * ICON_BORDER_PX - g) / 2;
        int x0 = ox + 6 * s, x1 = ox + 18 * s, x, y, fg = 0;

        CHECK_INT(render(k_square, size, px, NULL), 0);
        for (y = 0; y < size; y++)
            for (x = 0; x < size; x++) {
                uint16_t p = px[y * size + x];
                int inside = x >= x0 && x < x1 && y >= x0 && y < x1;
                if (!in_corner(x, y, size)) CHECK(is_base(p));
                if (p == icon_rgb565(k_pal.fg)) { fg++; CHECK(inside); }
                else CHECK(!inside);
            }
        CHECK_INT(fg, (12 * s) * (12 * s));
    }
}

static void test_border_is_two_pixels_of_the_border_colour(void)
{
    static const int sizes[] = { 16, 24, 32, 40, 48, 64 };
    uint16_t px[MAXPX];
    uint16_t border = icon_rgb565(k_pal.border), tile = icon_rgb565(k_pal.tile);
    int i;

    for (i = 0; i < 6; i++) {
        int size = sizes[i], m = size / 2, k;
        CHECK_INT(render(k_square, size, px, NULL), 0);
        for (k = 0; k < ICON_BORDER_PX; k++) {
            CHECK(px[m * size + k] == border);
            CHECK(px[m * size + size - 1 - k] == border);
            CHECK(px[k * size + m] == border);
            CHECK(px[(size - 1 - k) * size + m] == border);
        }
        CHECK(px[m * size + ICON_BORDER_PX] == tile);
        CHECK(px[m * size + size - 1 - ICON_BORDER_PX] == tile);
        CHECK(px[ICON_BORDER_PX * size + m] == tile);
        CHECK(px[(size - 1 - ICON_BORDER_PX) * size + m] == tile);
    }
}

static void test_border_run_is_exactly_two_along_every_straight_edge(void)
{
    uint16_t px[MAXPX];
    uint16_t border = icon_rgb565(k_pal.border);
    int size = 64, x, y, run;

    CHECK_INT(render(k_square, size, px, NULL), 0);
    for (y = 8; y < size - 8; y++) {
        for (run = 0; run < size && px[y * size + run] == border; run++) {}
        CHECK_INT(run, ICON_BORDER_PX);
        for (run = 0; run < size && px[y * size + size - 1 - run] == border; run++) {}
        CHECK_INT(run, ICON_BORDER_PX);
    }
    for (x = 8; x < size - 8; x++) {
        for (run = 0; run < size && px[run * size + x] == border; run++) {}
        CHECK_INT(run, ICON_BORDER_PX);
        for (run = 0; run < size && px[(size - 1 - run) * size + x] == border; run++) {}
        CHECK_INT(run, ICON_BORDER_PX);
    }
}

static void test_circle_is_anti_aliased_only_on_its_rim(void)
{
    static const char circle[] =
        "<svg viewBox=\"0 0 24 24\"><circle cx=\"12\" cy=\"12\" r=\"8\" fill=\"accent\"/></svg>";
    uint16_t px[MAXPX];
    int size = 40, x, y, mixed = 0;

    CHECK_INT(render(circle, size, px, NULL), 0);
    CHECK(px[20 * size + 20] == icon_rgb565(k_pal.accent));
    CHECK(px[20 * size + 20 + 10] == icon_rgb565(k_pal.tile));
    CHECK(px[(20 - 10) * size + 20] == icon_rgb565(k_pal.tile));
    for (y = 0; y < size; y++)
        for (x = 0; x < size; x++) {
            int dx = 2 * x + 1 - size, dy = 2 * y + 1 - size;
            int d2 = dx * dx + dy * dy;
            uint16_t p = px[y * size + x];
            if (in_corner(x, y, size)) continue;
            if (!is_base(p)) {
                mixed++;
                CHECK(d2 >= 13 * 13 && d2 <= 18 * 18);
            }
            if (d2 < 14 * 14) CHECK(p == icon_rgb565(k_pal.accent));
            if (d2 > 18 * 18) CHECK(p != icon_rgb565(k_pal.accent));
        }
    CHECK(mixed > 20);
}

static void test_glyph_is_a_whole_multiple_of_the_grid(void)
{
    CHECK_INT(icon_glyph_px(64), 48);
    CHECK_INT(icon_glyph_px(48), 24);
    CHECK_INT(icon_glyph_px(40), 24);
    CHECK_INT(icon_glyph_px(32), 24);
    CHECK_INT(icon_glyph_px(24), 15);
}

static void test_every_category_icon_renders_in_the_arena(void)
{
    static const int sizes[] = { 64, 40, 32 };
    uint16_t px[MAXPX];
    int i, s;

    for (i = 0; i < ICON_DATA_COUNT; i++)
        for (s = 0; s < 3; s++) {
            int size = sizes[s], k, ink = 0;
            size_t high = 0;
            CHECK_INT(render(k_icons[i].svg, size, px, &high), 0);
            CHECK(high <= ICON_ARENA_BYTES);
            CHECK(px[0] == icon_rgb565(k_pal.bg));
            CHECK(px[size * size - 1] == icon_rgb565(k_pal.bg));
            for (k = 0; k < size * size; k++)
                if (px[k] == icon_rgb565(k_pal.cat)) ink++;
            CHECK(ink > size);
        }
}

static void test_render_is_deterministic_and_the_arena_reusable(void)
{
    uint16_t a[MAXPX], b[MAXPX];
    CHECK_INT(render(k_icons[1].svg, 64, a, NULL), 0);
    CHECK_INT(render(k_icons[1].svg, 64, b, NULL), 0);
    CHECK(memcmp(a, b, 64 * 64 * sizeof a[0]) == 0);
}

static void test_work_buffers_hold_every_category_icon(void)
{
    static const int sizes[] = { 64, 40, 32 };
    uint16_t px[MAXPX];
    int i, s;

    for (i = 0; i < ICON_DATA_COUNT; i++)
        for (s = 0; s < 3; s++) {
            NSVGarena arena;
            icon_svg_diag_t dg;
            icon_render_stats_t st = { 0, 0 };
            nsvgArenaInit(&arena, s_mem, sizeof s_mem);
            CHECK_INT(icon_render_stats(k_icons[i].svg, sizes[s], &k_pal, px, &arena, &dg, &st), 0);
            CHECK(st.edges > 0 && st.edges < ICON_MAX_EDGES);
            CHECK(st.active > 0 && st.active < 32);
        }
}

static float absdiff(float a, float b) { return a > b ? a - b : b - a; }

static void test_float_helpers_replace_the_libgcc_and_libm_calls(void)
{
    volatile float vb;
    float s, c, a, b;
    int q;

    for (q = 1; q <= 16; q++) CHECK(im_divf((float)(24 * q), 24.0f) == (float)q);
    CHECK(im_divf(5.0f, 0.0f) == 0.0f);
    for (a = -100.0f; a < 100.0f; a += 7.3f)
        for (b = -300.0f; b < 300.0f; b += 13.7f) {
            vb = b;
            if (vb > -0.01f && vb < 0.01f) continue;
            CHECK(absdiff(im_divf(a, vb), a / vb) <= 2e-7f * (a / vb < 0 ? -(a / vb) : (a / vb)) + 1e-30f);
        }
    CHECK(absdiff(im_sqrtf(2.0f), 1.41421356f) < 1e-6f);
    CHECK(absdiff(im_sqrtf(144.0f), 12.0f) < 1e-5f);
    CHECK(absdiff(im_atan2f(1.0f, 1.0f), 0.78539816f) < 1e-4f);
    CHECK(absdiff(im_atan2f(-1.0f, -1.0f), -2.3561945f) < 1e-4f);
    im_sincosf(0.5235988f, &s, &c);
    CHECK(absdiff(s, 0.5f) < 1e-5f && absdiff(c, 0.8660254f) < 1e-5f);
    im_sincosf(3.0f, &s, &c);
    CHECK(absdiff(s, 0.14112f) < 1e-4f && absdiff(c, -0.98999f) < 1e-4f);
}

static void test_bad_input_is_reported_not_drawn(void)
{
    uint16_t px[MAXPX];
    NSVGarena arena;
    icon_svg_diag_t dg;

    nsvgArenaInit(&arena, s_mem, sizeof s_mem);
    CHECK_INT(icon_render(k_square, 15, &k_pal, px, &arena, &dg), ICON_E_SIZE);
    nsvgArenaInit(&arena, s_mem, sizeof s_mem);
    CHECK_INT(icon_render(k_square, ICON_MAX_SIZE + 1, &k_pal, px, &arena, &dg), ICON_E_SIZE);
    nsvgArenaInit(&arena, s_mem, sizeof s_mem);
    CHECK_INT(icon_render("<svg viewBox=\"0 0 24 24\"><path fill=\"#fff\" d=\"M0 0L1 1\"/></svg>", 32, &k_pal,
                          px, &arena, &dg), ICON_E_RGB_FILL);
    CHECK_STR(dg.element, "path");
    nsvgArenaInit(&arena, s_mem, sizeof s_mem);
    CHECK_INT(icon_render("<svg viewBox=\"0 0 0.0001 0.0001\"><path d=\"M0 0L1 1L0 1Z\"/></svg>", 32, &k_pal,
                          px, &arena, &dg), ICON_E_VIEWBOX);
    nsvgArenaInit(&arena, s_mem, sizeof s_mem);
    CHECK_INT(icon_render("<svg viewBox=\"0 0 0.01 0.01\"><path d=\"M0 0L1000 0L0 1000Z\"/></svg>", 32, &k_pal,
                          px, &arena, &dg), ICON_E_PATH);
    nsvgArenaInit(&arena, s_mem, 2048);
    CHECK_INT(icon_render(k_icons[1].svg, 64, &k_pal, px, &arena, &dg), ICON_E_NOMEM);
}

static void test_extreme_scale_documents_never_overflow_the_edge_setup(void)
{
    static const char *const docs[] = {
        "<svg viewBox=\"0 0 0.01 0.01\"><path d=\"M0 0L500 0.01L0 0.01Z\"/></svg>",
        "<svg viewBox=\"0 0 0.01 0.01\"><path d=\"M0 0L0.02 0.0001L0 0.01Z\"/></svg>",
        "<svg viewBox=\"0 0 0.01 0.01\"><path d=\"M-0.01 -0.01L0.02 0.0001L0.02 0.02L-0.01 0.02Z\"/></svg>",
        "<svg viewBox=\"0 0 0.01 0.01\"><path d=\"M0 0L0.02 0.00001L0 0.00002Z\"/></svg>",
        "<svg viewBox=\"0 0 0.01 0.01\"><circle cx=\"0.005\" cy=\"0.005\" r=\"0.02\"/></svg>",
        "<svg viewBox=\"0 0 24 24\"><path d=\"M0 0L48 0.0001L0 24Z\"/></svg>",
        "<svg viewBox=\"0 0 24 24\"><path d=\"M0 0L16000 0.01L0 24Z\"/></svg>",
    };
    static const int sizes[] = { 16, 32, 64 };
    uint16_t px[MAXPX];
    int i, s;

    for (i = 0; i < (int)(sizeof docs / sizeof docs[0]); i++) {
        for (s = 0; s < 3; s++) {
            int rc = render(docs[i], sizes[s], px, NULL);
            CHECK(rc == 0 || rc == ICON_E_PATH || rc == ICON_E_NOMEM);
        }
    }
    CHECK_INT(render(docs[0], 64, px, NULL), ICON_E_PATH);
    CHECK_INT(render(docs[1], 64, px, NULL), 0);
}

static int render_a(const char *svg, int size, uint16_t *out, uint8_t *alpha, size_t *high)
{
    NSVGarena arena;
    icon_svg_diag_t dg;
    int rc;
    nsvgArenaInit(&arena, s_mem, sizeof s_mem);
    rc = icon_render_alpha(svg, size, &k_pal, out, alpha, &arena, &dg);
    if (high) *high = arena.high;
    return rc;
}

static unsigned alpha_at(const uint8_t *a, int size, int x, int y)
{
    return (a[y * ICON_ALPHA_STRIDE(size) + (x >> 1)] >> ((x & 1) * 4)) & 15u;
}

/* The tile's shape as alpha: the corners are transparent, the tile is opaque, the
 * pixels outside carry the border colour and everything inside is what the opaque
 * render draws. */
static void test_alpha_plane_is_the_tiles_rounded_shape(void)
{
    static const int sizes[] = { 16, 32, 40, 64 };
    uint16_t px[MAXPX], flat[MAXPX];
    uint8_t al[ICON_ALPHA_STRIDE(ICON_MAX_SIZE) * ICON_MAX_SIZE];
    int i;

    for (i = 0; i < 4; i++) {
        int size = sizes[i], x, y, partial = 0, clear = 0;

        CHECK_INT(render_a(k_square, size, px, al, NULL), 0);
        CHECK_INT(render(k_square, size, flat, NULL), 0);
        CHECK_INT(alpha_at(al, size, 0, 0), 0);
        CHECK_INT(alpha_at(al, size, size - 1, 0), 0);
        CHECK_INT(alpha_at(al, size, 0, size - 1), 0);
        CHECK_INT(alpha_at(al, size, size - 1, size - 1), 0);
        CHECK_INT(alpha_at(al, size, size / 2, size / 2), 15);
        CHECK_INT(alpha_at(al, size, size / 2, 0), 15);          /* straight edges are whole */
        CHECK_INT(alpha_at(al, size, 0, size / 2), 15);
        for (y = 0; y < size; y++)
            for (x = 0; x < size; x++) {
                unsigned a = alpha_at(al, size, x, y);
                if (!in_corner(x, y, size)) {
                    CHECK_INT(a, 15);
                    CHECK_INT(px[y * size + x], flat[y * size + x]);   /* the same picture */
                    continue;
                }
                if (a > 0 && a < 15) partial++;
                if (a == 0) clear++;
                if (a < 15 && a > 0)
                    CHECK_INT(px[y * size + x], icon_rgb565(k_pal.border));   /* the object's colour */
            }
        CHECK(partial > 0);          /* anti-aliased, not a stair */
        CHECK(clear > 0);
    }
}

/* The 800x480 board asks for 128, 80 and 64 px: every size the board facts can produce,
 * up to ICON_MAX_SIZE, must render inside the arena the device allocates. */
static void test_the_sizes_a_wide_screen_asks_for_render_in_the_arena(void)
{
    static const int sizes[] = { 16, 24, 32, 40, 48, 56, 64, 80, 96, 128, 192 };
    static uint16_t px[MAXPX];
    static uint8_t al[ICON_ALPHA_STRIDE(ICON_MAX_SIZE) * ICON_MAX_SIZE];
    size_t high = 0;
    unsigned i;
    int k;

    for (i = 0; i < sizeof sizes / sizeof sizes[0]; i++)
        for (k = 0; k < ICON_DATA_COUNT; k++) {
            CHECK_INT(render_a(k_icons[k].svg, sizes[i], px, al, &high), 0);
            CHECK(high <= ICON_ARENA_BYTES);
            CHECK_INT(alpha_at(al, sizes[i], 0, 0), 0);
            CHECK_INT(alpha_at(al, sizes[i], sizes[i] / 2, sizes[i] / 2), 15);
        }
    CHECK_INT(render(k_square, ICON_MAX_SIZE, px, NULL), 0);
    CHECK_INT(render(k_square, ICON_MAX_SIZE + 1, px, NULL), ICON_E_SIZE);
}

static void test_alpha_render_is_deterministic_and_fits_the_arena(void)
{
    static uint16_t a[MAXPX], b[MAXPX];
    static uint8_t aa[ICON_ALPHA_STRIDE(ICON_MAX_SIZE) * ICON_MAX_SIZE], ab[sizeof aa];
    size_t high_alpha = 0, high_flat = 0;
    int i;

    for (i = 0; i < ICON_DATA_COUNT; i++) {
        CHECK_INT(render_a(k_icons[i].svg, 64, a, aa, &high_alpha), 0);
        CHECK_INT(render_a(k_icons[i].svg, 64, b, ab, NULL), 0);
        CHECK(memcmp(a, b, 64 * 64 * sizeof a[0]) == 0);
        CHECK(memcmp(aa, ab, ICON_ALPHA_STRIDE(64) * 64) == 0);
        CHECK_INT(render(k_icons[i].svg, 64, b, &high_flat), 0);
        CHECK(high_alpha <= ICON_ARENA_BYTES);
        CHECK(high_alpha == high_flat);   /* the extra pass costs no arena */
    }
}

int main(void)
{
    test_alpha_plane_is_the_tiles_rounded_shape();
    test_the_sizes_a_wide_screen_asks_for_render_in_the_arena();
    test_alpha_render_is_deterministic_and_fits_the_arena();
    test_extreme_scale_documents_never_overflow_the_edge_setup();
    test_square_edges_have_no_intermediate_colour();
    test_border_is_two_pixels_of_the_border_colour();
    test_border_run_is_exactly_two_along_every_straight_edge();
    test_circle_is_anti_aliased_only_on_its_rim();
    test_glyph_is_a_whole_multiple_of_the_grid();
    test_every_category_icon_renders_in_the_arena();
    test_render_is_deterministic_and_the_arena_reusable();
    test_work_buffers_hold_every_category_icon();
    test_float_helpers_replace_the_libgcc_and_libm_calls();
    test_bad_input_is_reported_not_drawn();
    return t_report("test_icon_render");
}
