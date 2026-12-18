/*
 * libgfx on an 800 x 480 /dev/fb0 (the MIPI-DSI board): every primitive reaches every
 * column, whatever the context mode, and no per-row stack buffer is written past its
 * end. The SHIPPED sdk/display/gfx.c and gfx_alpha.c are included with the kernel-facing
 * calls replaced by a fake framebuffer; the Makefile builds this test with
 * AddressSanitizer, so a row buffer overrun on the stack aborts the run.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdint.h>
#include <stdarg.h>
#include <errno.h>

#include "tassert.h"

#define open   t_open
#define ioctl  t_ioctl
#define write  t_write
#define close  t_close

static int  t_open(const char *path, int flags, ...);
static int  t_ioctl(int fd, unsigned long req, ...);
static long t_write(int fd, const void *buf, unsigned long n);
static int  t_close(int fd);

#include "../../sdk/display/gfx.c"
#include "../../sdk/display/gfx_alpha.c"

#define W 800
#define H 480

static uint16_t s_fb[W * H];
static int      s_pos_x, s_pos_y;
static int      s_flushes;
static int      s_overruns;
static size_t   s_widest_write;

static int t_open(const char *path, int flags, ...)
{
    (void)flags;
    return strcmp(path, "/dev/fb0") == 0 ? 7 : -1;
}

static int t_ioctl(int fd, unsigned long req, ...)
{
    (void)fd;
    va_list ap;
    va_start(ap, req);
    void *arg = va_arg(ap, void *);
    va_end(ap);
    if (req == FB_GET_INFO) {
        fb_info_t *i = arg;
        i->width = W; i->height = H; i->bpp = 16; i->stride = W * 2;
    } else if (req == FB_SET_POS) {
        const fb_pos_t *p = arg;
        s_pos_x = p->x; s_pos_y = p->y;
    } else if (req == FB_FLUSH || req == FB_FLUSH_RECT) {
        s_flushes++;
    }
    return 0;
}

static long t_write(int fd, const void *buf, unsigned long n)
{
    (void)fd;
    size_t at = ((size_t)s_pos_y * W + s_pos_x) * 2;
    if (at + n > sizeof s_fb) { s_overruns++; return -1; }
    if (n > s_widest_write) s_widest_write = n;
    memcpy((uint8_t *)s_fb + at, buf, n);
    return (long)n;
}

static int t_close(int fd) { (void)fd; return 0; }

disp_ctx_t *disp_open(void) { return NULL; }
uint16_t disp_width(const disp_ctx_t *c)  { (void)c; return 0; }
uint16_t disp_height(const disp_ctx_t *c) { (void)c; return 0; }
void disp_close(disp_ctx_t *c) { (void)c; }
int disp_fill_area(disp_ctx_t *c, uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color)
{
    (void)c; (void)x; (void)y; (void)w; (void)h; (void)color;
    return -1;
}
void disp_write_area(disp_ctx_t *c, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                     const uint16_t *px)
{
    (void)c; (void)x; (void)y; (void)w; (void)h; (void)px;
    s_overruns++;
}

static void clear_fb(uint16_t v)
{
    for (size_t i = 0; i < (size_t)W * H; i++) s_fb[i] = v;
    s_flushes = s_overruns = 0;
    s_widest_write = 0;
}

static bool all_equal(uint16_t v)
{
    for (size_t i = 0; i < (size_t)W * H; i++)
        if (s_fb[i] != v) return false;
    return true;
}

static const gfx_mode_t k_modes[] = {
    GFX_MODE_STREAM, GFX_MODE_BUFFERED, GFX_MODE_AUTO, GFX_MODE_BANDED,
};

static void fill_cb(gfx_ctx_t *g, void *user)
{
    gfx_fill(g, *(uint16_t *)user);
}

static void rect_cb(gfx_ctx_t *g, void *user)
{
    (void)user;
    gfx_fill(g, 0x0000);
    gfx_rect(g, 0, 0, W, H, 0x1357);
    gfx_rect(g, W - 100, 100, 100, 10, 0xAAAA);
}

static void test_fill_and_rect_cover_all_800_columns_in_every_mode(void)
{
    for (unsigned m = 0; m < sizeof k_modes / sizeof k_modes[0]; m++) {
        clear_fb(0x0000);
        gfx_ctx_t *g = gfx_open_mode(k_modes[m]);
        CHECK(g != NULL);
        uint16_t w = 0, h = 0;
        gfx_get_info(g, &w, &h);
        CHECK_INT(w, W);
        CHECK_INT(h, H);

        uint16_t c = 0x1234;
        gfx_frame(g, fill_cb, &c);
        CHECK(all_equal(0x1234));
        CHECK_INT(s_overruns, 0);

        gfx_frame(g, rect_cb, NULL);
        CHECK_INT(s_fb[0], 0x1357);
        CHECK_INT(s_fb[W - 1], 0x1357);
        CHECK_INT(s_fb[(H - 1) * W + W - 1], 0x1357);
        CHECK_INT(s_fb[105 * W + W - 1], 0xAAAA);
        CHECK_INT(s_fb[105 * W + W - 100], 0xAAAA);
        CHECK_INT(s_fb[105 * W + W - 101], 0x1357);
        CHECK_INT(s_overruns, 0);
        gfx_close(g);
    }
}

static void test_a_stream_fill_writes_pieces_no_wider_than_a_piece(void)
{
    clear_fb(0x0000);
    gfx_ctx_t *g = gfx_open_mode(GFX_MODE_STREAM);
    gfx_fill(g, 0xBEEF);
    gfx_flush(g);
    CHECK(all_equal(0xBEEF));
    CHECK(s_widest_write <= GFX_ROW_PIECE_PX * sizeof(uint16_t));
    CHECK_INT(s_flushes, 1);

    gfx_rect(g, 10, 20, 781, 3, 0x1111);          /* 3 pieces: 320 + 320 + 141 */
    CHECK_INT(s_fb[20 * W + 10], 0x1111);
    CHECK_INT(s_fb[22 * W + 790], 0x1111);
    CHECK_INT(s_fb[22 * W + 791], 0xBEEF);
    CHECK_INT(s_fb[23 * W + 400], 0xBEEF);
    gfx_close(g);
}

static uint16_t s_src[W * 4];
static uint8_t  s_alpha[GFX_ALPHA_STRIDE(W) * 4];

static void test_blit_and_alpha_blits_reach_column_799(void)
{
    for (int i = 0; i < W * 4; i++) s_src[i] = (uint16_t)(i * 3 + 1);

    for (unsigned m = 0; m < sizeof k_modes / sizeof k_modes[0]; m++) {
        clear_fb(0x0000);
        gfx_ctx_t *g = gfx_open_mode(k_modes[m]);
        gfx_blit(g, 0, 10, W, 4, s_src);
        gfx_flush(g);
        CHECK_INT(s_fb[10 * W + W - 1], (uint16_t)(W - 1) * 3 + 1);
        CHECK_INT(s_fb[13 * W + W - 1], (uint16_t)((3 * W + W - 1) * 3 + 1));
        CHECK_INT(s_overruns, 0);
        gfx_close(g);
    }

    memset(s_alpha, 0xFF, sizeof s_alpha);
    for (gfx_mode_t m = GFX_MODE_BUFFERED; m <= GFX_MODE_STREAM; m++) {   /* 0 and 1 */
        clear_fb(0x0000);
        gfx_ctx_t *g = gfx_open_mode(m);
        gfx_blit_alpha(g, 0, 20, W, 4, s_src, s_alpha, 0x0000);
        gfx_flush(g);
        CHECK_INT(s_fb[20 * W + 0], 1);
        CHECK_INT(s_fb[20 * W + 319], (uint16_t)(319 * 3 + 1));
        CHECK_INT(s_fb[20 * W + 320], (uint16_t)(320 * 3 + 1));
        CHECK_INT(s_fb[23 * W + W - 1], (uint16_t)((3 * W + W - 1) * 3 + 1));
        CHECK_INT(s_overruns, 0);
        gfx_close(g);
    }
}

static void test_alpha_rect_and_text_reach_the_last_columns(void)
{
    clear_fb(0x0000);
    gfx_ctx_t *g = gfx_open_mode(GFX_MODE_BUFFERED);
    gfx_fill(g, 0x0000);
    gfx_rect_alpha(g, W - 10, 5, 10, 2, 0xFFFF, GFX_ALPHA_MAX);
    gfx_text(g, W - 8, 30, "#", 0xFFFF, 0x2222);
    gfx_text_over(g, W - 8, 60, "#", 0xFFFF, 0x4444);
    gfx_flush(g);
    CHECK_INT(s_fb[5 * W + W - 1], 0xFFFF);
    CHECK_INT(s_fb[6 * W + W - 10], 0xFFFF);
    CHECK_INT(s_fb[5 * W + W - 11], 0x0000);

    int fg = 0, bg = 0, other = 0;
    for (int y = 30; y < 38; y++)
        for (int x = W - 8; x < W; x++) {
            uint16_t p = s_fb[y * W + x];
            if (p == 0xFFFF) fg++; else if (p == 0x2222) bg++; else other++;
        }
    CHECK(fg > 0 && bg > 0);
    CHECK_INT(other, 0);

    int over_fg = 0;
    for (int y = 60; y < 68; y++)
        for (int x = W - 8; x < W; x++)
            if (s_fb[y * W + x] == 0xFFFF) over_fg++;
    CHECK_INT(over_fg, fg);
    CHECK_INT(s_overruns, 0);
    gfx_close(g);
}

static void test_a_scaled_glyph_is_the_font_pixel_squared(void)
{
    clear_fb(0x0000);
    gfx_ctx_t *g = gfx_open_mode(GFX_MODE_BUFFERED);
    gfx_fill(g, 0x0000);
    gfx_text(g, 0, 0, "A", 0xFFFF, 0x2222);
    gfx_text_scaled(g, W - 16, 0, "A", 0xFFFF, 0x2222, 2);
    gfx_text_scaled(g, 0, 40, "A", 0xFFFF, 0x2222, 1);
    gfx_flush(g);
    for (int gy = 0; gy < 8; gy++)
        for (int gx = 0; gx < 8; gx++) {
            uint16_t one = s_fb[gy * W + gx];
            CHECK_INT(s_fb[(40 + gy) * W + gx], one);
            for (int dy = 0; dy < 2; dy++)
                for (int dx = 0; dx < 2; dx++)
                    CHECK_INT(s_fb[(gy * 2 + dy) * W + (W - 16) + gx * 2 + dx], one);
        }

    gfx_fill(g, 0x0000);
    gfx_text_scaled(g, W - 16, 100, "AB", 0xFFFF, 0x2222, 2);   /* 'B' wraps, as gfx_text does */
    gfx_flush(g);
    CHECK_INT(s_fb[116 * W + W - 16] != 0x0000, 1);             /* B's cell, one line down */
    CHECK_INT(s_fb[116 * W + W - 1] != 0x0000, 1);
    gfx_text_scaled(g, 0, 200, "x", 0xFFFF, 0x2222, 9);          /* clamped to the largest */
    gfx_flush(g);
    CHECK_INT(s_fb[(200 + GFX_FONT_H * GFX_TEXT_SCALE_MAX - 1) * W + 0] != 0x0000, 1);
    CHECK_INT(s_overruns, 0);
    gfx_close(g);
}

int main(void)
{
    test_fill_and_rect_cover_all_800_columns_in_every_mode();
    test_a_stream_fill_writes_pieces_no_wider_than_a_piece();
    test_blit_and_alpha_blits_reach_column_799();
    test_alpha_rect_and_text_reach_the_last_columns();
    test_a_scaled_glyph_is_the_font_pixel_squared();
    return t_report("test_gfx_wide");
}
