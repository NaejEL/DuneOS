/*
 * libimage: .dr format 0 (RGB565) and format 1 (RGB565 with a 4-bit alpha plane,
 * each row its pixels then its alpha bytes), from the SHIPPED sdk/image/libimage.c
 * with open/read/close redirected to an in-memory file and the gfx_blit it ends in
 * recorded.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "duneos/gfx.h"
#include "tassert.h"

#define MAX_IMG 8192

static uint8_t s_file[MAX_IMG];
static size_t  s_len, s_pos;
static int     s_have;
static int     s_reads;

static int t_open(const char *path, int flags, ...)
{
    (void)flags;
    if (!s_have || strcmp(path, "/t.dr") != 0) return -1;
    s_pos = 0;
    return 9;
}

static size_t s_read_at[64], s_read_n[64];

static ssize_t t_read(int fd, void *buf, size_t n)
{
    (void)fd;
    if (s_reads < 64) { s_read_at[s_reads] = s_pos; s_read_n[s_reads] = n; }
    s_reads++;
    size_t left = s_pos < s_len ? s_len - s_pos : 0;
    if (n > left) n = left;
    memcpy(buf, s_file + s_pos, n);
    s_pos += n;
    return (ssize_t)n;
}

static int t_close(int fd) { (void)fd; return 0; }

static int s_malloc_fails;
static void *t_malloc(size_t n) { return s_malloc_fails ? NULL : malloc(n); }

#define open(...)       t_open(__VA_ARGS__)
#define read(fd, b, n)  t_read(fd, b, n)
#define close(fd)       t_close(fd)
#define malloc(n)       t_malloc(n)

#include "../../sdk/image/libimage.c"

#undef open
#undef read
#undef close
#undef malloc

static struct { int x, y, w, h; uint16_t px[2048]; } s_blit[32];
static int s_nblit;

void gfx_blit(gfx_ctx_t *c, int x, int y, int w, int h, const uint16_t *px)
{
    (void)c;
    if (s_nblit < 32) {
        s_blit[s_nblit].x = x; s_blit[s_nblit].y = y;
        s_blit[s_nblit].w = w; s_blit[s_nblit].h = h;
        size_t n = (size_t)w * (size_t)h;
        memcpy(s_blit[s_nblit].px, px, (n > 2048 ? 2048 : n) * 2);
    }
    s_nblit++;
}

static int s_dummy;
#define S ((gfx_ctx_t *)&s_dummy)

static uint16_t pxval(int x, int y) { return (uint16_t)(0x1000 + y * 16 + x); }

/* A w x h image: format 0, or format 1 with alpha (x + y) & 15. */
static void make(int w, int h, unsigned fmt)
{
    uint16_t hdr[4] = { 0xD12E, (uint16_t)w, (uint16_t)h, (uint16_t)fmt };
    memcpy(s_file, hdr, sizeof hdr);
    uint8_t *o = s_file + 8;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++, o += 2) { uint16_t v = pxval(x, y); memcpy(o, &v, 2); }
        if (fmt != 1) continue;
        memset(o, 0, (size_t)(w + 1) / 2);
        for (int x = 0; x < w; x++) o[x >> 1] |= (uint8_t)(((x + y) & 15) << ((x & 1) * 4));
        o += (w + 1) / 2;
    }
    s_len = (size_t)(o - s_file);
    s_have = 1;
}

static void test_format_0_loads_as_it_always_did(void)
{
    make(5, 3, 0);
    CHECK_INT(s_len, 8 + 5 * 3 * 2);
    duneos_image_t im;
    CHECK_INT(duneos_image_load_dr("/t.dr", &im), 0);
    CHECK_INT(im.width, 5);
    CHECK_INT(im.height, 3);
    CHECK_INT(im.format, DUNEOS_IMAGE_FMT_RGB565);
    CHECK(im.alpha == NULL);
    CHECK_INT(im.pixels[0], pxval(0, 0));
    CHECK_INT(im.pixels[2 * 5 + 4], pxval(4, 2));
    duneos_image_free(&im);
    CHECK(im.pixels == NULL && im.alpha == NULL);
}

static void test_format_1_loads_the_pixels_and_the_alpha_plane(void)
{
    make(5, 3, 1);
    CHECK_INT(s_len, 8 + 3 * (5 * 2 + 3));
    duneos_image_t im;
    CHECK_INT(duneos_image_load_dr("/t.dr", &im), 0);
    CHECK_INT(im.format, DUNEOS_IMAGE_FMT_RGB565_A4);
    CHECK(im.alpha != NULL);
    for (int y = 0; y < 3; y++)
        for (int x = 0; x < 5; x++) {
            CHECK_INT(im.pixels[y * 5 + x], pxval(x, y));
            CHECK_INT(gfx_alpha_at(im.alpha + y * GFX_ALPHA_STRIDE(5), x), (x + y) & 15);
        }
    duneos_image_free(&im);
}

static void test_a_short_or_unknown_file_is_refused_and_leaves_nothing(void)
{
    duneos_image_t im;
    make(5, 3, 1);
    s_len -= 2;                                   /* the last alpha row is short */
    CHECK_INT(duneos_image_load_dr("/t.dr", &im), -4);
    CHECK(im.pixels == NULL && im.alpha == NULL);

    make(5, 3, 0);
    s_len -= 1;
    CHECK_INT(duneos_image_load_dr("/t.dr", &im), -4);

    make(5, 3, 0);
    uint16_t two = 2;
    memcpy(s_file + 6, &two, 2);                  /* a format this reader does not know */
    CHECK_INT(duneos_image_load_dr("/t.dr", &im), -2);
    uint16_t w, h;
    CHECK_INT(duneos_image_info_dr("/t.dr", &w, &h), -2);

    make(5, 3, 0);
    uint16_t bad = 0xBEEF;
    memcpy(s_file, &bad, 2);
    CHECK_INT(duneos_image_load_dr("/t.dr", &im), -2);

    make(5, 3, 0);
    memset(s_file + 2, 0, 2);                     /* zero width */
    CHECK_INT(duneos_image_load_dr("/t.dr", &im), -2);
    CHECK_INT(duneos_image_load_dr("/missing.dr", &im), -1);
}

static void test_info_reads_either_format(void)
{
    uint16_t w = 0, h = 0;
    make(7, 2, 0);
    CHECK_INT(duneos_image_info_dr("/t.dr", &w, &h), 0);
    CHECK(w == 7 && h == 2);
    make(9, 4, 1);
    CHECK_INT(duneos_image_info_dr("/t.dr", &w, &h), 0);
    CHECK(w == 9 && h == 4);
}

static void test_blit_of_format_0_sends_the_rows_in_one_blit(void)
{
    make(5, 3, 0);
    s_nblit = 0;
    s_reads = 0;
    CHECK_INT(duneos_image_blit_dr(S, 10, 20, "/t.dr"), 0);
    CHECK_INT(s_nblit, 1);
    CHECK_INT(s_blit[0].h, 3);
    CHECK(s_blit[0].x == 10 && s_blit[0].y == 20 && s_blit[0].w == 5 && s_blit[0].h == 3);
    for (int y = 0; y < 3; y++)
        for (int x = 0; x < 5; x++) CHECK_INT(s_blit[0].px[y * 5 + x], pxval(x, y));
}

static void test_blit_of_format_1_lays_transparent_pixels_over_the_colour(void)
{
    make(5, 3, 1);
    s_nblit = 0;
    s_reads = 0;
    const uint16_t under = 0x07E0;
    CHECK_INT(duneos_image_blit_dr_over(S, 0, 0, "/t.dr", under), 0);
    CHECK_INT(s_nblit, 1);
    CHECK_INT(s_blit[0].h, 3);
    for (int y = 0; y < 3; y++)
        for (int x = 0; x < 5; x++)
            CHECK_INT(s_blit[0].px[y * 5 + x], gfx_blend565(under, pxval(x, y), (x + y) & 15));
    CHECK_INT(s_blit[0].px[0], under);            /* alpha 0 */

    s_nblit = 0;
    CHECK_INT(duneos_image_blit_dr(S, 0, 0, "/t.dr"), 0);   /* black: what a flat PNG meant */
    CHECK_INT(s_blit[0].px[0], 0x0000);
}

/* A picture taller than one buffer: whole rows per blit, in order, every pixel
 * where it belongs (odd width: the alpha rows are odd-sized, so rows sit at odd
 * offsets in the buffer). */
static void test_a_tall_picture_is_sent_in_buffer_sized_runs(void)
{
    enum { W = 7, H = 400 };                      /* 8 + 400 * 18 = 7208 B */
    make(W, H, 1);
    s_nblit = 0;
    const uint16_t under = 0x001F;
    CHECK_INT(duneos_image_blit_dr_over(S, 3, 4, "/t.dr", under), 0);
    CHECK_INT(s_nblit, 2);                        /* 227 rows, then 173 */
    int y = 0;
    for (int i = 0; i < s_nblit && i < 32; i++) {
        CHECK_INT(s_blit[i].x, 3);
        CHECK_INT(s_blit[i].y, 4 + y);
        for (int n = 0; n < W * s_blit[i].h; n += 13) {
            int px = n % W, py = y + n / W;
            CHECK_INT(s_blit[i].px[n], gfx_blend565(under, pxval(px, py), (px + py) & 15));
        }
        y += s_blit[i].h;
    }
    CHECK_INT(y, H);
}

/* After the header, the rows are read as many at a time as a 4096-byte block the
 * heap lends for the call holds; without one the picture is not drawn. */
static void test_the_file_is_read_in_blocks_from_the_heap(void)
{
    make(7, 400, 1);
    s_reads = 0;
    CHECK_INT(duneos_image_blit_dr_over(S, 0, 0, "/t.dr", 0), 0);
    CHECK_INT(s_reads, 3);
    CHECK(s_read_at[0] == 0 && s_read_n[0] == 8);
    CHECK(s_read_at[1] == 8 && s_read_n[1] == 227 * 18);
    CHECK(s_read_at[2] == 8 + 227 * 18 && s_read_n[2] == 173 * 18);

    s_malloc_fails = 1;
    s_nblit = 0;
    CHECK_INT(duneos_image_blit_dr_over(S, 0, 0, "/t.dr", 0), -3);
    CHECK_INT(s_nblit, 0);
    s_malloc_fails = 0;
}

/* A row of up to 480 pixels, with or without alpha; never a wider one. */
static void test_blit_refuses_a_row_wider_than_480(void)
{
    make(480, 1, 1);
    s_len = 8 + 480 * 2 + 240;
    CHECK_INT(duneos_image_blit_dr_over(S, 0, 0, "/t.dr", 0), 0);
    make(480, 1, 0);
    s_len = 8 + 480 * 2;
    CHECK_INT(duneos_image_blit_dr(S, 0, 0, "/t.dr"), 0);
    make(481, 1, 0);
    CHECK_INT(duneos_image_blit_dr(S, 0, 0, "/t.dr"), -2);
}

int main(void)
{
    test_format_0_loads_as_it_always_did();
    test_format_1_loads_the_pixels_and_the_alpha_plane();
    test_a_short_or_unknown_file_is_refused_and_leaves_nothing();
    test_info_reads_either_format();
    test_blit_of_format_0_sends_the_rows_in_one_blit();
    test_blit_of_format_1_lays_transparent_pixels_over_the_colour();
    test_a_tall_picture_is_sent_in_buffer_sized_runs();
    test_the_file_is_read_in_blocks_from_the_heap();
    test_blit_refuses_a_row_wider_than_480();
    return t_report("test_image_dr");
}
