#include "duneos/gfx.h"
#include "duneos/font8x8.h"
#include "duneos/fb_ioctl.h"
#include "duneos/disp.h"

#include <fcntl.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <stdio.h>
#include <time.h>

typedef enum { GFX_BACKEND_DISP, GFX_BACKEND_FB0, GFX_BACKEND_NONE } gfx_backend_t;

struct gfx_ctx {
    gfx_backend_t  backend;
    gfx_mode_t     mode;      /* effective: BUFFERED, STREAM or BANDED */
    bool           fb_auto;   /* AUTO on /dev/fb0: the kernel buffer is the back-buffer */
    bool           banded_req;
    bool           in_frame;
    uint32_t       first_frame_us;   /* first full-screen gfx_frame, 0 until drawn */
    uint16_t       width;
    uint16_t       height;
    uint16_t      *buf;       /* BUFFERED only */
    uint16_t      *band;      /* BANDED only */
    uint16_t       band_h;
    /* Where primitives land when not streaming: buf, or the current band. */
    uint16_t      *dst;
    int            dst_stride;
    int            dst_x0, dst_y0;
    int            cx1, cy1, cx2, cy2;   /* clip, screen coordinates */
    union {
        int          fd;     /* GFX_BACKEND_FB0 */
        disp_ctx_t  *disp;   /* GFX_BACKEND_DISP */
    };
};

static void clip_reset(gfx_ctx_t *c)
{
    c->cx1 = 0; c->cy1 = 0; c->cx2 = c->width; c->cy2 = c->height;
}

static void bind_buf(gfx_ctx_t *c)
{
    c->dst = c->buf;
    c->dst_stride = c->width;
    c->dst_x0 = 0;
    c->dst_y0 = 0;
}

static uint16_t *pix(const gfx_ctx_t *c, int x, int y)
{
    return c->dst + (size_t)(y - c->dst_y0) * c->dst_stride + (x - c->dst_x0);
}

static bool clip_rect(const gfx_ctx_t *c, int *x1, int *y1, int *x2, int *y2)
{
    if (*x1 < c->cx1) *x1 = c->cx1;
    if (*y1 < c->cy1) *y1 = c->cy1;
    if (*x2 > c->cx2) *x2 = c->cx2;
    if (*y2 > c->cy2) *y2 = c->cy2;
    return *x1 < *x2 && *y1 < *y2;
}

/* ---- open / close -------------------------------------------------------- */

/* Failure-step diagnostic — set whenever gfx_open returns NULL.
 * Apps read it via gfx_last_error() and use distinct duneos_exit() codes
 * to identify which step broke without needing kernel-side logs. */
static int s_gfx_last_error = 0;

int gfx_last_error(void) { return s_gfx_last_error; }

static int default_band_h(uint16_t w, uint16_t h)
{
    int row = (int)w * (int)sizeof(uint16_t);
    int lines = row > 0 ? GFX_BAND_BYTES / row : 1;
    if (lines < 1) lines = 1;
    if (lines > h) lines = h;
    return lines;
}

static bool band_alloc(gfx_ctx_t *c, int lines)
{
    if (lines < 1) lines = 1;
    if (lines > c->height) lines = c->height;
    c->band = malloc((size_t)lines * c->width * sizeof(uint16_t));
    if (!c->band) { c->band_h = 0; return false; }
    c->band_h = (uint16_t)lines;
    return true;
}

static gfx_ctx_t *ctx_make(gfx_backend_t be, uint16_t w, uint16_t h, gfx_mode_t req,
                           bool fb, int err_ctx, int err_buf)
{
    gfx_ctx_t *c = malloc(sizeof(*c));
    if (!c) { s_gfx_last_error = err_ctx; return NULL; }
    memset(c, 0, sizeof(*c));
    c->backend = be;
    c->width   = w;
    c->height  = h;
    c->mode    = GFX_MODE_STREAM;
    clip_reset(c);

    if (req == GFX_MODE_AUTO) {
        if (fb) c->fb_auto = true;
        else    req = GFX_MODE_BANDED;
    }
    if (req == GFX_MODE_BUFFERED) {
        size_t n = (size_t)w * h * sizeof(uint16_t);
        c->buf = malloc(n);
        if (!c->buf) { s_gfx_last_error = err_buf; free(c); return NULL; }
        memset(c->buf, 0, n);
        c->mode = GFX_MODE_BUFFERED;
        bind_buf(c);
    } else if (req == GFX_MODE_BANDED) {
        c->banded_req = true;
        if (band_alloc(c, default_band_h(w, h))) c->mode = GFX_MODE_BANDED;
    }
    return c;
}

gfx_ctx_t *gfx_open_mode(gfx_mode_t mode)
{
    s_gfx_last_error = 0;

    /* Tier B: kernel PSRAM framebuffer */
    int fd = open("/dev/fb0", O_RDWR);
    if (fd >= 0) {
        fb_info_t info;
        if (ioctl(fd, FB_GET_INFO, &info) == 0) {
            gfx_ctx_t *ctx = ctx_make(GFX_BACKEND_FB0, info.width, info.height,
                                      mode, true, 2, 3);
            if (!ctx) { close(fd); return NULL; }
            ctx->fd = fd;
            return ctx;
        }
        s_gfx_last_error = 1;
        close(fd);
    }

    /* Tier A: chip-agnostic SDK display via libdisp */
    disp_ctx_t *disp = disp_open();
    if (disp) {
        gfx_ctx_t *ctx = ctx_make(GFX_BACKEND_DISP, disp_width(disp), disp_height(disp),
                                  mode, false, 5, 6);
        if (!ctx) { disp_close(disp); return NULL; }
        ctx->disp = disp;
        return ctx;
    }
    if (s_gfx_last_error == 0) s_gfx_last_error = 4;

    return NULL;
}

gfx_ctx_t *gfx_open(void) { return gfx_open_mode(GFX_MODE_BUFFERED); }

void gfx_close(gfx_ctx_t *ctx)
{
    if (!ctx) return;
    if (ctx->backend == GFX_BACKEND_FB0)
        close(ctx->fd);
    else if (ctx->backend == GFX_BACKEND_DISP)
        disp_close(ctx->disp);
    /* GFX_BACKEND_NONE (offscreen canvas): no device to close. */
    if (ctx->buf) free(ctx->buf);
    if (ctx->band) free(ctx->band);
    free(ctx);
}

gfx_mode_t gfx_effective_mode(const gfx_ctx_t *ctx)
{
    if (!ctx) return GFX_MODE_STREAM;
    return ctx->fb_auto ? GFX_MODE_BUFFERED : ctx->mode;
}

int gfx_set_band_height(gfx_ctx_t *ctx, int lines)
{
    if (!ctx || lines < 1) return -EINVAL;
    if (!ctx->banded_req) return -EINVAL;
    if (ctx->in_frame) return -EBUSY;
    if (lines > ctx->height) lines = ctx->height;
    if (ctx->band && ctx->band_h == lines) return 0;
    free(ctx->band);
    ctx->band = NULL;
    if (!band_alloc(ctx, lines)) { ctx->mode = GFX_MODE_STREAM; return -ENOMEM; }
    ctx->mode = GFX_MODE_BANDED;
    return 0;
}

/* ---- offscreen canvas (partial rendering) ------------------------------- */

/* An offscreen canvas is just a BUFFERED gfx_ctx with no backing device: all
 * the gfx_* primitives already draw into ctx->buf with ctx->width as stride,
 * so a canvas reuses every drawing op unchanged. The app draws a moving region
 * into the canvas in RAM, then pushes it to the live display in ONE blit — the
 * TFT_eSPI/LVGL sprite model. No full-screen clear on the panel ⇒ no flicker.
 * RAM cost is w*h*2 bytes, so size the canvas to the region that moves, not the
 * whole screen. */
gfx_ctx_t *gfx_canvas_new(int w, int h)
{
    if (w <= 0 || h <= 0) return NULL;
    gfx_ctx_t *ctx = malloc(sizeof(*ctx));
    if (!ctx) return NULL;
    memset(ctx, 0, sizeof(*ctx));
    ctx->buf = malloc((size_t)w * h * sizeof(uint16_t));
    if (!ctx->buf) { free(ctx); return NULL; }
    memset(ctx->buf, 0, (size_t)w * h * sizeof(uint16_t));
    ctx->width   = (uint16_t)w;
    ctx->height  = (uint16_t)h;
    ctx->backend = GFX_BACKEND_NONE;
    ctx->mode    = GFX_MODE_BUFFERED;
    clip_reset(ctx);
    bind_buf(ctx);
    return ctx;
}

void gfx_canvas_present(gfx_ctx_t *display, const gfx_ctx_t *canvas, int x, int y)
{
    if (!display || !canvas) return;
    gfx_blit(display, x, y, canvas->width, canvas->height, canvas->buf);
}

void gfx_canvas_free(gfx_ctx_t *canvas)
{
    if (!canvas) return;
    if (canvas->buf) free(canvas->buf);
    free(canvas);
}

void gfx_get_info(const gfx_ctx_t *ctx, uint16_t *w, uint16_t *h)
{
    if (!ctx) return;
    if (w) *w = ctx->width;
    if (h) *h = ctx->height;
}

/* ---- STREAM helpers ----------------------------------------------------- */

/* Write `w*h` host-endian RGB565 pixels at (x,y) on whichever backend is
 * active. The buffer must be width*height*2 bytes. Used by STREAM draw ops. */
static void stream_write_area(gfx_ctx_t *c, int x, int y, int w, int h,
                              const uint16_t *pixels)
{
    if (c->backend == GFX_BACKEND_DISP) {
        disp_write_area(c->disp, (uint16_t)x, (uint16_t)y,
                                  (uint16_t)w, (uint16_t)h, pixels);
    } else {
        /* FB0: one SET_POS + write PER ROW. fb_write memcpys linearly into
         * the framebuffer at a byte offset (drv_fb_st7789.c:113), so a single
         * write of w*h pixels lays the whole rect out along one row and wraps:
         * an 8x8 glyph came out 64 px wide and 1 px high. The comment here
         * already said "row by row"; the code did not. FB_FLUSH happens at
         * gfx_flush(). */
        for (int row = 0; row < h; row++) {
            fb_pos_t pos = { .x = (uint16_t)x, .y = (uint16_t)(y + row) };
            ioctl(c->fd, FB_SET_POS, &pos);
            write(c->fd, pixels + (size_t)row * w, (size_t)w * sizeof(uint16_t));
        }
    }
}

/* Max display width DuneOS supports today. Used for stack-allocated row
 * buffers in STREAM mode. 320 covers ST7789 + most parallel TFTs. */
#define GFX_STREAM_MAX_ROW_PX  GFX_MAX_ROW_PX

/* ---- drawing ------------------------------------------------------------- */

void gfx_rect(gfx_ctx_t *ctx, int x, int y, int w, int h, uint16_t color)
{
    if (!ctx || w <= 0 || h <= 0) return;
    int x1 = x, y1 = y, x2 = x + w, y2 = y + h;
    if (!clip_rect(ctx, &x1, &y1, &x2, &y2)) return;
    int rw = x2 - x1;

    if (ctx->dst) {
        for (int row = y1; row < y2; row++) {
            uint16_t *p = pix(ctx, x1, row);
            for (int col = 0; col < rw; col++) p[col] = color;
        }
        return;
    }
    /* STREAM: compose one row of the colour (rw pixels), write rh times. */
    uint16_t row[GFX_STREAM_MAX_ROW_PX];
    if (rw > GFX_STREAM_MAX_ROW_PX) return;
    for (int i = 0; i < rw; i++) row[i] = color;
    for (int yy = y1; yy < y2; yy++)
        stream_write_area(ctx, x1, yy, rw, 1, row);
}

void gfx_fill(gfx_ctx_t *ctx, uint16_t color)
{
    if (!ctx) return;
    gfx_rect(ctx, 0, 0, ctx->width, ctx->height, color);
}

void gfx_pixel(gfx_ctx_t *ctx, int x, int y, uint16_t color)
{
    if (!ctx || x < ctx->cx1 || y < ctx->cy1 || x >= ctx->cx2 || y >= ctx->cy2) return;
    if (ctx->dst) {
        *pix(ctx, x, y) = color;
        return;
    }
    /* STREAM: single-pixel disp write. Slow — apps doing many gfx_pixel calls
     * in STREAM should refactor to gfx_rect / a buffered row instead. */
    stream_write_area(ctx, x, y, 1, 1, &color);
}

/* Render one 8×8 glyph into a stack buffer; written by gfx_text in STREAM
 * mode. Returns the buffer ready for stream_write_area. */
static void rasterize_glyph(const uint8_t *glyph, uint16_t fg, uint16_t bg,
                            uint16_t out[GFX_FONT_W * GFX_FONT_H])
{
    for (int row = 0; row < GFX_FONT_H; row++)
        for (int col = 0; col < GFX_FONT_W; col++)
            out[row * GFX_FONT_W + col] = ((glyph[row] >> col) & 1) ? fg : bg;
}

void gfx_text(gfx_ctx_t *ctx, int x, int y,
              const char *s, uint16_t fg, uint16_t bg)
{
    if (!ctx || !s) return;
    int cx = x, cy = y;

    if (ctx->dst) {
        for (; *s; s++) {
            unsigned char c = (unsigned char)*s;
            if (c == '\n') { cx = x; cy += GFX_FONT_H; continue; }
            if (c < 32 || c > 127) c = '?';
            if (cx + GFX_FONT_W > ctx->cx1 && cx < ctx->cx2 &&
                cy + GFX_FONT_H > ctx->cy1 && cy < ctx->cy2) {
                const uint8_t *glyph = font8x8_basic[c - 32];
                for (int row = 0; row < GFX_FONT_H; row++) {
                    int py = cy + row;
                    if (py < ctx->cy1 || py >= ctx->cy2) continue;
                    for (int col = 0; col < GFX_FONT_W; col++) {
                        int px = cx + col;
                        if (px < ctx->cx1 || px >= ctx->cx2) continue;
                        *pix(ctx, px, py) = (glyph[row] >> col) & 1 ? fg : bg;
                    }
                }
            }
            cx += GFX_FONT_W;
            if (cx + GFX_FONT_W > ctx->width) { cx = x; cy += GFX_FONT_H; }
        }
        return;
    }

    /* STREAM: rasterize one glyph into a stack buffer, stream_write_area
     * per char, clipped to the clip rectangle. */
    uint16_t cbuf[GFX_FONT_W * GFX_FONT_H];
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '\n') { cx = x; cy += GFX_FONT_H; continue; }
        if (c < 32 || c > 127) c = '?';
        int dx = cx, dy = cy, ex = cx + GFX_FONT_W, ey = cy + GFX_FONT_H;
        if (clip_rect(ctx, &dx, &dy, &ex, &ey)) {
            rasterize_glyph(font8x8_basic[c - 32], fg, bg, cbuf);
            int dw = ex - dx, dh = ey - dy;
            if (dw == GFX_FONT_W && dh == GFX_FONT_H) {
                stream_write_area(ctx, dx, dy, GFX_FONT_W, GFX_FONT_H, cbuf);
            } else {
                for (int row = 0; row < dh; row++)
                    stream_write_area(ctx, dx, dy + row, dw, 1,
                                      &cbuf[(row + (dy - cy)) * GFX_FONT_W + (dx - cx)]);
            }
        }
        cx += GFX_FONT_W;
        if (cx + GFX_FONT_W > ctx->width) { cx = x; cy += GFX_FONT_H; }
    }
}

void gfx_blit(gfx_ctx_t *ctx, int x, int y, int w, int h,
              const uint16_t *pixels)
{
    if (!ctx || !pixels || w <= 0 || h <= 0) return;
    int x1 = x, y1 = y, x2 = x + w, y2 = y + h;
    if (!clip_rect(ctx, &x1, &y1, &x2, &y2)) return;
    int cw = x2 - x1, ch = y2 - y1;
    int src_off_x = x1 - x;
    int src_off_y = y1 - y;

    if (ctx->dst) {
        for (int row = 0; row < ch; row++) {
            const uint16_t *src = pixels + (size_t)(src_off_y + row) * w + src_off_x;
            memcpy(pix(ctx, x1, y1 + row), src, (size_t)cw * sizeof(uint16_t));
        }
        return;
    }
    /* STREAM: one SPI transaction for the whole clipped rect. If the source
     * is unclipped (cw == w && ch == h), pass the buffer through directly.
     * Otherwise we'd have to allocate a contiguous clipped copy — instead
     * write row by row to avoid heap allocation in STREAM. */
    if (cw == w && ch == h) {
        stream_write_area(ctx, x1, y1, cw, ch, pixels);
    } else {
        for (int row = 0; row < ch; row++) {
            const uint16_t *src = pixels + (size_t)(src_off_y + row) * w + src_off_x;
            stream_write_area(ctx, x1, y1 + row, cw, 1, src);
        }
    }
}

/* ---- flush --------------------------------------------------------------- */

void gfx_flush(gfx_ctx_t *ctx)
{
    if (!ctx) return;
    if (!ctx->buf) {
        /* STREAM / BANDED / AUTO: on FB0 the kernel buffer still has to be
         * pushed to SPI; on DISP draws went out at draw time. */
        if (ctx->backend == GFX_BACKEND_FB0 && !ctx->in_frame)
            ioctl(ctx->fd, FB_FLUSH, NULL);
        return;
    }
    /* BUFFERED: push the whole back-buffer. */
    size_t total = (size_t)ctx->width * ctx->height * sizeof(uint16_t);
    if (ctx->backend == GFX_BACKEND_FB0) {
        fb_pos_t pos = { .x = 0, .y = 0 };
        ioctl(ctx->fd, FB_SET_POS, &pos);
        write(ctx->fd, ctx->buf, total);
        ioctl(ctx->fd, FB_FLUSH, NULL);
    } else if (ctx->backend == GFX_BACKEND_DISP) {
        disp_write_area(ctx->disp, 0, 0, ctx->width, ctx->height, ctx->buf);
    }
}

void gfx_region(gfx_ctx_t *ctx, int x, int y, int w, int h)
{
    if (!ctx || ctx->in_frame) return;
    if (ctx->buf && ctx->backend != GFX_BACKEND_FB0) { gfx_flush(ctx); return; }
    if (ctx->backend != GFX_BACKEND_FB0) return;
    int x1 = x < 0 ? 0 : x, y1 = y < 0 ? 0 : y;
    int x2 = x + w > ctx->width ? ctx->width : x + w;
    int y2 = y + h > ctx->height ? ctx->height : y + h;
    if (x1 >= x2 || y1 >= y2) return;
    /* A back-buffer holds the rectangle: only its rows go to the kernel buffer,
     * not the whole screen. */
    for (int row = ctx->buf ? y1 : y2; row < y2; row++)
        stream_write_area(ctx, x1, row, x2 - x1, 1, ctx->buf + (size_t)row * ctx->width + x1);
    fb_rect_t r = { .x = (uint16_t)x1, .y = (uint16_t)y1,
                    .w = (uint16_t)(x2 - x1), .h = (uint16_t)(y2 - y1) };
    ioctl(ctx->fd, FB_FLUSH_RECT, &r);
}

/* ---- frames -------------------------------------------------------------- */

static void frame_banded(gfx_ctx_t *c, int x1, int y1, int x2, int y2,
                         gfx_frame_fn fn, void *user)
{
    int bh = c->band_h;
    for (int g = (y1 / bh) * bh; g < y2; g += bh) {
        int top = g < y1 ? y1 : g;
        int bot = g + bh > y2 ? y2 : g + bh;
        c->dst        = c->band;
        c->dst_stride = x2 - x1;
        c->dst_x0     = x1;
        c->dst_y0     = top;
        c->cx1 = x1; c->cx2 = x2; c->cy1 = top; c->cy2 = bot;
        fn(c, user);
        stream_write_area(c, x1, top, x2 - x1, bot - top, c->band);
    }
    c->dst = NULL;
}

static void frame_run(gfx_ctx_t *c, int x, int y, int w, int h, bool region,
                      gfx_frame_fn fn, void *user)
{
    if (!c || !fn || c->in_frame) return;
    int x1 = x, y1 = y, x2 = x + w, y2 = y + h;
    if (x1 < 0) x1 = 0;
    if (y1 < 0) y1 = 0;
    if (x2 > c->width)  x2 = c->width;
    if (y2 > c->height) y2 = c->height;
    if (x1 >= x2 || y1 >= y2) return;

    bool time_it = !region && c->first_frame_us == 0;
    struct timespec t0;
    if (time_it) clock_gettime(CLOCK_MONOTONIC, &t0);

    c->in_frame = true;
    if (c->mode == GFX_MODE_BANDED && c->band) {
        frame_banded(c, x1, y1, x2, y2, fn, user);
    } else {
        c->cx1 = x1; c->cx2 = x2; c->cy1 = y1; c->cy2 = y2;
        fn(c, user);
    }
    clip_reset(c);
    c->in_frame = false;

    if (c->buf) {
        gfx_flush(c);
    } else if (c->backend == GFX_BACKEND_FB0) {
        if (region) {
            fb_rect_t r = { .x = (uint16_t)x1, .y = (uint16_t)y1,
                            .w = (uint16_t)(x2 - x1), .h = (uint16_t)(y2 - y1) };
            ioctl(c->fd, FB_FLUSH_RECT, &r);
        } else {
            ioctl(c->fd, FB_FLUSH, NULL);
        }
    }

    if (time_it) {
        struct timespec t1;
        clock_gettime(CLOCK_MONOTONIC, &t1);
        long long us = (long long)(t1.tv_sec - t0.tv_sec) * 1000000LL
                     + (t1.tv_nsec - t0.tv_nsec) / 1000;
        c->first_frame_us = us < 1 ? 1 : (uint32_t)us;
    }
}

void gfx_frame(gfx_ctx_t *ctx, gfx_frame_fn fn, void *user)
{
    if (!ctx) return;
    frame_run(ctx, 0, 0, ctx->width, ctx->height, false, fn, user);
}

void gfx_frame_region(gfx_ctx_t *ctx, int x, int y, int w, int h,
                      gfx_frame_fn fn, void *user)
{
    if (!ctx || w <= 0 || h <= 0) return;
    frame_run(ctx, x, y, w, h, true, fn, user);
}

uint32_t gfx_first_frame_us(const gfx_ctx_t *ctx)
{
    return ctx ? ctx->first_frame_us : 0;
}

int gfx_describe(const gfx_ctx_t *ctx, char *buf, size_t n)
{
    if (!ctx || !buf || n == 0) return -EINVAL;
    const char *name = ctx->fb_auto ? "AUTO->FB0"
                     : ctx->mode == GFX_MODE_BANDED   ? "BANDED"
                     : ctx->mode == GFX_MODE_BUFFERED ? "BUFFERED" : "STREAM";
    size_t bytes = ctx->band ? (size_t)ctx->band_h * ctx->width * sizeof(uint16_t)
                 : ctx->buf  ? (size_t)ctx->width * ctx->height * sizeof(uint16_t) : 0;
    return snprintf(buf, n, "gfx: mode=%s %ux%u band_lines=%u bytes=%u frame: first %u us",
                    name, ctx->width, ctx->height, ctx->band_h,
                    (unsigned)bytes, (unsigned)ctx->first_frame_us);
}
