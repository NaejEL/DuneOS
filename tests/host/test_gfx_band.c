/*
 * GFX-AUTO-01: libgfx banded drawing, AUTO choice and the STREAM fallback.
 * Compiles the SHIPPED sdk/display/gfx.c; only the kernel-facing calls it makes
 * (open/ioctl/write/close, malloc, libdisp) are replaced by recording stubs.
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

static void *(*const real_malloc)(size_t) = malloc;

#define open   t_open
#define ioctl  t_ioctl
#define write  t_write
#define close  t_close
#define malloc t_malloc

static int  t_open(const char *path, int flags, ...);
static int  t_ioctl(int fd, unsigned long req, ...);
static long t_write(int fd, const void *buf, unsigned long n);
static int  t_close(int fd);
static void *t_malloc(size_t n);

#include "../../sdk/display/gfx.c"

#define PW_MAX 320
#define PH_MAX 170

static int      s_fb_present;
static int      s_fb_w, s_fb_h;
static int      s_disp_w, s_disp_h;
static int      s_fail_big_malloc;
static int      s_big_mallocs;
static int      s_flush, s_flush_rect;
static fb_rect_t s_last_rect;
static unsigned long s_written;

static uint16_t s_panel[PW_MAX * PH_MAX];
static uint8_t  s_hits[PW_MAX * PH_MAX];

typedef struct { int x, y, w, h; uint16_t first; } wlog_t;
static wlog_t s_log[512];
static int    s_nlog;
static int    s_cbs;

static int t_open(const char *path, int flags, ...)
{
    (void)flags;
    if (strcmp(path, "/dev/fb0") == 0 && s_fb_present) return 7;
    return -1;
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
        i->width = (uint16_t)s_fb_w;
        i->height = (uint16_t)s_fb_h;
        return 0;
    }
    if (req == FB_FLUSH) s_flush++;
    if (req == FB_FLUSH_RECT) { s_flush_rect++; s_last_rect = *(fb_rect_t *)arg; }
    return 0;
}

static long t_write(int fd, const void *buf, unsigned long n)
{
    (void)fd; (void)buf;
    s_written += n;
    return (long)n;
}

static int t_close(int fd) { (void)fd; return 0; }

static void *t_malloc(size_t n)
{
    if (n >= 1000) {
        s_big_mallocs++;
        if (s_fail_big_malloc) return NULL;
    }
    return real_malloc(n);
}

static int s_disp_token;
disp_ctx_t *disp_open(void) { return (disp_ctx_t *)&s_disp_token; }
uint16_t disp_width(const disp_ctx_t *c)  { (void)c; return (uint16_t)s_disp_w; }
uint16_t disp_height(const disp_ctx_t *c) { (void)c; return (uint16_t)s_disp_h; }
void disp_close(disp_ctx_t *c) { (void)c; }

void disp_write_area(disp_ctx_t *c, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                     const uint16_t *px)
{
    (void)c;
    if (s_nlog < (int)(sizeof(s_log) / sizeof(s_log[0])))
        s_log[s_nlog++] = (wlog_t){ x, y, w, h, px[0] };
    for (int r = 0; r < h; r++)
        for (int q = 0; q < w; q++) {
            size_t i = (size_t)(y + r) * PW_MAX + x + q;
            s_panel[i] = px[(size_t)r * w + q];
            s_hits[i]++;
        }
}

static int s_fill_ok, s_fills;

int disp_fill_area(disp_ctx_t *c, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                   uint16_t color)
{
    (void)c;
    if (!s_fill_ok) return -1;
    s_fills++;
    for (int r = 0; r < h; r++)
        for (int q = 0; q < w; q++) {
            size_t i = (size_t)(y + r) * PW_MAX + x + q;
            s_panel[i] = color;
            s_hits[i]++;
        }
    return 0;
}

static void reset(int fb, int w, int h)
{
    s_fill_ok = s_fills = 0;
    s_fb_present = fb;
    s_fb_w = s_disp_w = w;
    s_fb_h = s_disp_h = h;
    s_fail_big_malloc = 0;
    s_big_mallocs = 0;
    s_flush = s_flush_rect = 0;
    s_nlog = 0;
    s_cbs = 0;
    memset(s_panel, 0, sizeof(s_panel));
    memset(s_hits, 0, sizeof(s_hits));
}

static uint16_t s_src[260 * 155];

static void scene(gfx_ctx_t *g, void *user)
{
    (void)user;
    s_cbs++;
    gfx_fill(g, 0x1111);
    gfx_blit(g, -10, -10, 260, 155, s_src);
    gfx_rect(g, 10, 10, 50, 20, 0x2222);
    gfx_text(g, 100, 14, "Hg", 0xFFFF, 0x0000);
    gfx_text(g, 230, 125, "AB", 0xF800, 0x001F);
    gfx_blit(g, 30, 60, 8, 8, s_src);
    gfx_pixel(g, -1, 5, 0x3333);
    gfx_pixel(g, 500, 500, 0x3333);
    gfx_pixel(g, 240, 0, 0x3333);
    gfx_pixel(g, 33, 33, 0x4444);
}

static void fill_cb(gfx_ctx_t *g, void *user)
{
    s_cbs++;
    gfx_fill(g, *(uint16_t *)user);
}

static void test_split_240(void)
{
    reset(0, 240, 135);
    gfx_ctx_t *g = gfx_open_mode(GFX_MODE_BANDED);
    CHECK(g != NULL);
    CHECK_INT(gfx_effective_mode(g), GFX_MODE_BANDED);
    uint16_t c = 0x1234;
    gfx_frame(g, fill_cb, &c);
    CHECK_INT(s_cbs, 17);
    CHECK_INT(s_nlog, 17);
    int y = 0;
    for (int i = 0; i < s_nlog; i++) {
        CHECK_INT(s_log[i].y, y);
        CHECK_INT(s_log[i].h, i < 16 ? 8 : 7);
        CHECK_INT(s_log[i].x, 0);
        CHECK_INT(s_log[i].w, 240);
        CHECK(s_log[i].w * s_log[i].h * 2 <= GFX_BAND_BYTES);
        y += s_log[i].h;
    }
    CHECK_INT(y, 135);
    gfx_close(g);
}

static void test_split_320(void)
{
    reset(0, 320, 170);
    gfx_ctx_t *g = gfx_open_mode(GFX_MODE_BANDED);
    uint16_t c = 1;
    gfx_frame(g, fill_cb, &c);
    CHECK_INT(s_log[0].h, 6);
    CHECK_INT(s_nlog, 29);
    CHECK_INT(s_cbs, 29);
    gfx_close(g);
}

static void test_equals_buffered(void)
{
    for (size_t i = 0; i < sizeof(s_src) / sizeof(s_src[0]); i++)
        s_src[i] = (uint16_t)(i * 7 + 1);

    reset(0, 240, 135);
    gfx_ctx_t *b = gfx_open_mode(GFX_MODE_BUFFERED);
    gfx_frame(b, scene, NULL);
    static uint16_t ref[PW_MAX * PH_MAX];
    memcpy(ref, s_panel, sizeof(ref));
    gfx_close(b);

    reset(0, 240, 135);
    gfx_ctx_t *g = gfx_open_mode(GFX_MODE_AUTO);
    CHECK_INT(gfx_effective_mode(g), GFX_MODE_BANDED);
    gfx_frame(g, scene, NULL);
    CHECK(memcmp(ref, s_panel, sizeof(ref)) == 0);
    int once = 1;
    for (int y = 0; y < 135; y++)
        for (int x = 0; x < 240; x++)
            if (s_hits[y * PW_MAX + x] != 1) once = 0;
    CHECK(once);
    CHECK_INT(s_nlog, 17);
    gfx_close(g);
}

static void test_region(void)
{
    reset(0, 240, 135);
    gfx_ctx_t *g = gfx_open_mode(GFX_MODE_BANDED);
    uint16_t c = 0x7777;
    gfx_frame_region(g, 50, 20, 100, 40, fill_cb, &c);
    CHECK_INT(s_cbs, 6);
    CHECK_INT(s_nlog, 6);
    int outside = 0, inside = 0;
    for (int y = 0; y < 135; y++)
        for (int x = 0; x < 240; x++) {
            int in = x >= 50 && x < 150 && y >= 20 && y < 60;
            if (s_hits[y * PW_MAX + x]) {
                if (!in) outside++;
                else if (s_panel[y * PW_MAX + x] == 0x7777) inside++;
            }
        }
    CHECK_INT(outside, 0);
    CHECK_INT(inside, 100 * 40);
    gfx_close(g);
}

static void test_outside_frame_is_stream(void)
{
    reset(0, 240, 135);
    gfx_ctx_t *s = gfx_open_mode(GFX_MODE_STREAM);
    gfx_rect(s, 10, 10, 50, 20, 0x2222);
    gfx_text(s, 100, 14, "Hg", 0xFFFF, 0x0000);
    static wlog_t ref[512];
    int nref = s_nlog;
    memcpy(ref, s_log, sizeof(ref));
    static uint16_t pref[PW_MAX * PH_MAX];
    memcpy(pref, s_panel, sizeof(pref));
    gfx_close(s);

    reset(0, 240, 135);
    gfx_ctx_t *g = gfx_open_mode(GFX_MODE_BANDED);
    gfx_rect(g, 10, 10, 50, 20, 0x2222);
    gfx_text(g, 100, 14, "Hg", 0xFFFF, 0x0000);
    CHECK(nref > 0);
    CHECK_INT(s_nlog, nref);
    CHECK(memcmp(ref, s_log, sizeof(wlog_t) * (size_t)nref) == 0);
    CHECK(memcmp(pref, s_panel, sizeof(pref)) == 0);
    gfx_close(g);
}

static void test_auto_fb0(void)
{
    reset(1, 320, 170);
    gfx_ctx_t *g = gfx_open_mode(GFX_MODE_AUTO);
    CHECK(g != NULL);
    CHECK_INT(gfx_effective_mode(g), GFX_MODE_BUFFERED);
    CHECK_INT(s_big_mallocs, 0);
    uint16_t c = 5;
    gfx_frame(g, fill_cb, &c);
    CHECK_INT(s_cbs, 1);
    CHECK_INT(s_flush, 1);
    CHECK_INT(s_flush_rect, 0);

    gfx_frame_region(g, 10, 20, 30, 40, fill_cb, &c);
    CHECK_INT(s_cbs, 2);
    CHECK_INT(s_flush, 1);
    CHECK_INT(s_flush_rect, 1);
    CHECK_INT(s_last_rect.x, 10);
    CHECK_INT(s_last_rect.y, 20);
    CHECK_INT(s_last_rect.w, 30);
    CHECK_INT(s_last_rect.h, 40);
    CHECK_INT(s_nlog, 0);
    gfx_close(g);
}

static void test_region_flush_is_one_rect_on_fb0(void)
{
    reset(1, 320, 170);
    gfx_ctx_t *g = gfx_open_mode(GFX_MODE_STREAM);
    CHECK(g != NULL);
    gfx_rect(g, 0, 0, 320, 14, 0x1234);
    gfx_region(g, 0, 0, 320, 14);
    CHECK_INT(s_flush_rect, 1);
    CHECK_INT(s_flush, 0);
    CHECK_INT(s_last_rect.x, 0);
    CHECK_INT(s_last_rect.y, 0);
    CHECK_INT(s_last_rect.w, 320);
    CHECK_INT(s_last_rect.h, 14);

    gfx_region(g, 40, 50, 240, 70);
    gfx_region(g, 0, 156, 320, 14);
    CHECK_INT(s_flush_rect, 3);
    CHECK_INT(s_flush, 0);
    CHECK_INT(s_last_rect.y, 156);

    gfx_region(g, -5, -5, 20, 20);                 /* clipped to the screen */
    CHECK_INT(s_last_rect.x, 0);
    CHECK_INT(s_last_rect.y, 0);
    CHECK_INT(s_last_rect.w, 15);
    CHECK_INT(s_last_rect.h, 15);
    gfx_region(g, 300, 160, 100, 100);
    CHECK_INT(s_last_rect.w, 20);
    CHECK_INT(s_last_rect.h, 10);

    int n = s_flush_rect;
    gfx_region(g, 400, 10, 10, 10);                /* off the screen: nothing */
    gfx_region(g, 10, 10, 0, 10);
    gfx_region(NULL, 0, 0, 10, 10);
    CHECK_INT(s_flush_rect, n);
    CHECK_INT(s_flush, 0);
    gfx_close(g);

    reset(1, 320, 170);
    g = gfx_open_mode(GFX_MODE_AUTO);
    gfx_region(g, 0, 156, 320, 14);
    CHECK_INT(s_flush_rect, 1);
    CHECK_INT(s_flush, 0);
    gfx_close(g);
}

static void test_region_of_a_buffered_context_sends_only_its_rows(void)
{
    reset(1, 320, 170);
    gfx_ctx_t *g = gfx_open_mode(GFX_MODE_BUFFERED);
    CHECK(g != NULL);
    s_written = 0;
    gfx_region(g, 40, 50, 100, 20);
    CHECK_INT(s_flush_rect, 1);
    CHECK_INT(s_flush, 0);
    CHECK_INT(s_last_rect.x, 40);
    CHECK_INT(s_last_rect.y, 50);
    CHECK_INT(s_last_rect.w, 100);
    CHECK_INT(s_last_rect.h, 20);
    CHECK_INT(s_written, 100 * 20 * 2);        /* the rectangle, not 108,800 B */
    gfx_close(g);
}

static void test_region_flush_does_nothing_on_libdisp(void)
{
    reset(0, 240, 135);
    gfx_ctx_t *g = gfx_open_mode(GFX_MODE_STREAM);
    CHECK(g != NULL);
    gfx_rect(g, 0, 0, 240, 14, 0x1234);
    int logged = s_nlog;
    gfx_region(g, 0, 0, 240, 14);
    CHECK_INT(s_flush_rect, 0);
    CHECK_INT(s_flush, 0);
    CHECK_INT(s_nlog, logged);
    gfx_close(g);
}

static void test_alloc_failure_falls_back(void)
{
    int modes[2] = { GFX_MODE_AUTO, GFX_MODE_BANDED };
    for (int m = 0; m < 2; m++) {
        reset(0, 240, 135);
        s_fail_big_malloc = 1;
        gfx_ctx_t *g = gfx_open_mode((gfx_mode_t)modes[m]);
        CHECK(g != NULL);
        CHECK_INT(gfx_effective_mode(g), GFX_MODE_STREAM);
        uint16_t c = 9;
        gfx_frame(g, fill_cb, &c);
        CHECK_INT(s_cbs, 1);
        CHECK(s_nlog > 0);
        CHECK_INT(s_panel[0], 9);

        s_fail_big_malloc = 0;
        CHECK_INT(gfx_set_band_height(g, 8), 0);
        CHECK_INT(gfx_effective_mode(g), GFX_MODE_BANDED);
        gfx_close(g);
    }
}

static void test_band_height_setter(void)
{
    reset(0, 240, 135);
    gfx_ctx_t *g = gfx_open_mode(GFX_MODE_BANDED);
    CHECK_INT(gfx_set_band_height(g, 8), 0);
    uint16_t c = 2;
    gfx_frame(g, fill_cb, &c);
    CHECK_INT(s_cbs, 17);
    CHECK_INT(gfx_set_band_height(g, 0), -EINVAL);
    gfx_close(g);

    reset(0, 240, 135);
    g = gfx_open_mode(GFX_MODE_STREAM);
    CHECK_INT(gfx_set_band_height(g, 8), -EINVAL);
    gfx_close(g);
}

static void test_describe(void)
{
    char line[160];
    reset(0, 240, 135);
    gfx_ctx_t *g = gfx_open_mode(GFX_MODE_AUTO);
    CHECK_INT(gfx_first_frame_us(g), 0);
    uint16_t c = 1;
    gfx_frame(g, fill_cb, &c);
    CHECK(gfx_first_frame_us(g) > 0);
    CHECK(gfx_describe(g, line, sizeof(line)) > 0);
    CHECK(strstr(line, "mode=BANDED") != NULL);
    CHECK(strstr(line, "band_lines=8") != NULL);
    CHECK(strstr(line, "bytes=3840") != NULL);
    CHECK(strstr(line, "frame: first ") != NULL);
    CHECK_INT(gfx_describe(NULL, line, sizeof(line)), -EINVAL);
    gfx_close(g);

    reset(1, 320, 170);
    g = gfx_open_mode(GFX_MODE_AUTO);
    gfx_frame(g, fill_cb, &c);
    CHECK(gfx_describe(g, line, sizeof(line)) > 0);
    CHECK(strstr(line, "mode=AUTO->FB0") != NULL);
    CHECK(strstr(line, "bytes=0") != NULL);
    gfx_close(g);

    reset(0, 240, 135);
    g = gfx_open_mode(GFX_MODE_STREAM);
    CHECK(gfx_describe(g, line, sizeof(line)) > 0);
    CHECK(strstr(line, "mode=STREAM") != NULL);
    gfx_close(g);
}

/* A stream rectangle on a panel the app drives is one fill when the chip backend
 * has one, a write per row when it has none, and the same pixels either way. */
static void test_a_stream_rect_is_one_fill_when_the_backend_has_one(void)
{
    reset(0, 240, 135);
    gfx_ctx_t *g = gfx_open_mode(GFX_MODE_STREAM);
    gfx_rect(g, 10, 10, 50, 20, 0x2222);
    CHECK_INT(s_nlog, 20);
    static uint16_t pref[PW_MAX * PH_MAX];
    memcpy(pref, s_panel, sizeof(pref));
    gfx_close(g);

    reset(0, 240, 135);
    s_fill_ok = 1;
    g = gfx_open_mode(GFX_MODE_STREAM);
    gfx_rect(g, 10, 10, 50, 20, 0x2222);
    CHECK_INT(s_fills, 1);
    CHECK_INT(s_nlog, 0);
    CHECK(memcmp(pref, s_panel, sizeof(pref)) == 0);
    gfx_rect(g, 230, 130, 50, 20, 0x3333);        /* clipped to 10 x 5 */
    CHECK_INT(s_fills, 2);
    CHECK_INT(s_panel[134 * PW_MAX + 239], 0x3333);
    CHECK_INT(s_panel[129 * PW_MAX + 239], 0);
    gfx_close(g);
}

int main(void)
{
    test_split_240();
    test_split_320();
    test_equals_buffered();
    test_region();
    test_outside_frame_is_stream();
    test_auto_fb0();
    test_region_flush_is_one_rect_on_fb0();
    test_region_of_a_buffered_context_sends_only_its_rows();
    test_region_flush_does_nothing_on_libdisp();
    test_a_stream_rect_is_one_fill_when_the_backend_has_one();
    test_alloc_failure_falls_back();
    test_band_height_setter();
    test_describe();
    return t_report("test_gfx_band");
}
