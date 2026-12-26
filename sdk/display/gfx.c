#include "duneos/gfx.h"
#include "duneos/font8x8.h"
#include "duneos/fb_ioctl.h"
#include "duneos/disp.h"
#include "gfx_priv.h"
#include "gfx_backends.h"

#include <fcntl.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <stdio.h>
#include <time.h>

const uint8_t font8x8_basic[FONT8X8_GLYPHS][8] = {
    /* 0x20 SPACE */ { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    /* 0x21 !     */ { 0x18, 0x3C, 0x3C, 0x18, 0x18, 0x00, 0x18, 0x00 },
    /* 0x22 "     */ { 0x36, 0x36, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    /* 0x23 #     */ { 0x36, 0x36, 0x7F, 0x36, 0x7F, 0x36, 0x36, 0x00 },
    /* 0x24 $     */ { 0x0C, 0x3E, 0x03, 0x1E, 0x30, 0x1F, 0x0C, 0x00 },
    /* 0x25 %     */ { 0x00, 0x63, 0x33, 0x18, 0x0C, 0x66, 0x63, 0x00 },
    /* 0x26 &     */ { 0x1C, 0x36, 0x1C, 0x6E, 0x3B, 0x33, 0x6E, 0x00 },
    /* 0x27 '     */ { 0x06, 0x06, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00 },
    /* 0x28 (     */ { 0x18, 0x0C, 0x06, 0x06, 0x06, 0x0C, 0x18, 0x00 },
    /* 0x29 )     */ { 0x06, 0x0C, 0x18, 0x18, 0x18, 0x0C, 0x06, 0x00 },
    /* 0x2A *     */ { 0x00, 0x66, 0x3C, 0xFF, 0x3C, 0x66, 0x00, 0x00 },
    /* 0x2B +     */ { 0x00, 0x0C, 0x0C, 0x3F, 0x0C, 0x0C, 0x00, 0x00 },
    /* 0x2C ,     */ { 0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C, 0x06 },
    /* 0x2D -     */ { 0x00, 0x00, 0x00, 0x3F, 0x00, 0x00, 0x00, 0x00 },
    /* 0x2E .     */ { 0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C, 0x00 },
    /* 0x2F /     */ { 0x60, 0x30, 0x18, 0x0C, 0x06, 0x03, 0x01, 0x00 },
    /* 0x30 0     */ { 0x3E, 0x63, 0x73, 0x7B, 0x6F, 0x67, 0x3E, 0x00 },
    /* 0x31 1     */ { 0x0C, 0x0E, 0x0C, 0x0C, 0x0C, 0x0C, 0x3F, 0x00 },
    /* 0x32 2     */ { 0x1E, 0x33, 0x30, 0x1C, 0x06, 0x33, 0x3F, 0x00 },
    /* 0x33 3     */ { 0x1E, 0x33, 0x30, 0x1C, 0x30, 0x33, 0x1E, 0x00 },
    /* 0x34 4     */ { 0x38, 0x3C, 0x36, 0x33, 0x7F, 0x30, 0x78, 0x00 },
    /* 0x35 5     */ { 0x3F, 0x03, 0x1F, 0x30, 0x30, 0x33, 0x1E, 0x00 },
    /* 0x36 6     */ { 0x1C, 0x06, 0x03, 0x1F, 0x33, 0x33, 0x1E, 0x00 },
    /* 0x37 7     */ { 0x3F, 0x33, 0x30, 0x18, 0x0C, 0x0C, 0x0C, 0x00 },
    /* 0x38 8     */ { 0x1E, 0x33, 0x33, 0x1E, 0x33, 0x33, 0x1E, 0x00 },
    /* 0x39 9     */ { 0x1E, 0x33, 0x33, 0x3E, 0x30, 0x18, 0x0E, 0x00 },
    /* 0x3A :     */ { 0x00, 0x0C, 0x0C, 0x00, 0x00, 0x0C, 0x0C, 0x00 },
    /* 0x3B ;     */ { 0x00, 0x0C, 0x0C, 0x00, 0x00, 0x0C, 0x0C, 0x06 },
    /* 0x3C <     */ { 0x18, 0x0C, 0x06, 0x03, 0x06, 0x0C, 0x18, 0x00 },
    /* 0x3D =     */ { 0x00, 0x00, 0x3F, 0x00, 0x00, 0x3F, 0x00, 0x00 },
    /* 0x3E >     */ { 0x06, 0x0C, 0x18, 0x30, 0x18, 0x0C, 0x06, 0x00 },
    /* 0x3F ?     */ { 0x1E, 0x33, 0x30, 0x18, 0x0C, 0x00, 0x0C, 0x00 },
    /* 0x40 @     */ { 0x3E, 0x63, 0x7B, 0x7B, 0x7B, 0x03, 0x1E, 0x00 },
    /* 0x41 A     */ { 0x0C, 0x1E, 0x33, 0x33, 0x3F, 0x33, 0x33, 0x00 },
    /* 0x42 B     */ { 0x3F, 0x66, 0x66, 0x3E, 0x66, 0x66, 0x3F, 0x00 },
    /* 0x43 C     */ { 0x3C, 0x66, 0x03, 0x03, 0x03, 0x66, 0x3C, 0x00 },
    /* 0x44 D     */ { 0x1F, 0x36, 0x66, 0x66, 0x66, 0x36, 0x1F, 0x00 },
    /* 0x45 E     */ { 0x7F, 0x46, 0x16, 0x1E, 0x16, 0x46, 0x7F, 0x00 },
    /* 0x46 F     */ { 0x7F, 0x46, 0x16, 0x1E, 0x16, 0x06, 0x0F, 0x00 },
    /* 0x47 G     */ { 0x3C, 0x66, 0x03, 0x03, 0x73, 0x66, 0x7C, 0x00 },
    /* 0x48 H     */ { 0x33, 0x33, 0x33, 0x3F, 0x33, 0x33, 0x33, 0x00 },
    /* 0x49 I     */ { 0x1E, 0x0C, 0x0C, 0x0C, 0x0C, 0x0C, 0x1E, 0x00 },
    /* 0x4A J     */ { 0x78, 0x30, 0x30, 0x30, 0x33, 0x33, 0x1E, 0x00 },
    /* 0x4B K     */ { 0x67, 0x66, 0x36, 0x1E, 0x36, 0x66, 0x67, 0x00 },
    /* 0x4C L     */ { 0x0F, 0x06, 0x06, 0x06, 0x46, 0x66, 0x7F, 0x00 },
    /* 0x4D M     */ { 0x63, 0x77, 0x7F, 0x7F, 0x6B, 0x63, 0x63, 0x00 },
    /* 0x4E N     */ { 0x63, 0x67, 0x6F, 0x7B, 0x73, 0x63, 0x63, 0x00 },
    /* 0x4F O     */ { 0x1C, 0x36, 0x63, 0x63, 0x63, 0x36, 0x1C, 0x00 },
    /* 0x50 P     */ { 0x3F, 0x66, 0x66, 0x3E, 0x06, 0x06, 0x0F, 0x00 },
    /* 0x51 Q     */ { 0x1E, 0x33, 0x33, 0x33, 0x3B, 0x1E, 0x38, 0x00 },
    /* 0x52 R     */ { 0x3F, 0x66, 0x66, 0x3E, 0x36, 0x66, 0x67, 0x00 },
    /* 0x53 S     */ { 0x1E, 0x33, 0x07, 0x0E, 0x38, 0x33, 0x1E, 0x00 },
    /* 0x54 T     */ { 0x3F, 0x2D, 0x0C, 0x0C, 0x0C, 0x0C, 0x1E, 0x00 },
    /* 0x55 U     */ { 0x33, 0x33, 0x33, 0x33, 0x33, 0x33, 0x3F, 0x00 },
    /* 0x56 V     */ { 0x33, 0x33, 0x33, 0x33, 0x33, 0x1E, 0x0C, 0x00 },
    /* 0x57 W     */ { 0x63, 0x63, 0x63, 0x6B, 0x7F, 0x77, 0x63, 0x00 },
    /* 0x58 X     */ { 0x63, 0x63, 0x36, 0x1C, 0x1C, 0x36, 0x63, 0x00 },
    /* 0x59 Y     */ { 0x33, 0x33, 0x33, 0x1E, 0x0C, 0x0C, 0x1E, 0x00 },
    /* 0x5A Z     */ { 0x7F, 0x63, 0x31, 0x18, 0x4C, 0x66, 0x7F, 0x00 },
    /* 0x5B [     */ { 0x1E, 0x06, 0x06, 0x06, 0x06, 0x06, 0x1E, 0x00 },
    /* 0x5C \     */ { 0x03, 0x06, 0x0C, 0x18, 0x30, 0x60, 0x40, 0x00 },
    /* 0x5D ]     */ { 0x1E, 0x18, 0x18, 0x18, 0x18, 0x18, 0x1E, 0x00 },
    /* 0x5E ^     */ { 0x08, 0x1C, 0x36, 0x63, 0x00, 0x00, 0x00, 0x00 },
    /* 0x5F _     */ { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFF },
    /* 0x60 `     */ { 0x0C, 0x0C, 0x18, 0x00, 0x00, 0x00, 0x00, 0x00 },
    /* 0x61 a     */ { 0x00, 0x00, 0x1E, 0x30, 0x3E, 0x33, 0x6E, 0x00 },
    /* 0x62 b     */ { 0x07, 0x06, 0x06, 0x3E, 0x66, 0x66, 0x3B, 0x00 },
    /* 0x63 c     */ { 0x00, 0x00, 0x1E, 0x33, 0x03, 0x33, 0x1E, 0x00 },
    /* 0x64 d     */ { 0x38, 0x30, 0x30, 0x3E, 0x33, 0x33, 0x6E, 0x00 },
    /* 0x65 e     */ { 0x00, 0x00, 0x1E, 0x33, 0x3F, 0x03, 0x1E, 0x00 },
    /* 0x66 f     */ { 0x1C, 0x36, 0x06, 0x0F, 0x06, 0x06, 0x0F, 0x00 },
    /* 0x67 g     */ { 0x00, 0x00, 0x6E, 0x33, 0x33, 0x3E, 0x30, 0x1F },
    /* 0x68 h     */ { 0x07, 0x06, 0x36, 0x6E, 0x66, 0x66, 0x67, 0x00 },
    /* 0x69 i     */ { 0x0C, 0x00, 0x0E, 0x0C, 0x0C, 0x0C, 0x1E, 0x00 },
    /* 0x6A j     */ { 0x30, 0x00, 0x30, 0x30, 0x30, 0x33, 0x33, 0x1E },
    /* 0x6B k     */ { 0x07, 0x06, 0x66, 0x36, 0x1E, 0x36, 0x67, 0x00 },
    /* 0x6C l     */ { 0x0E, 0x0C, 0x0C, 0x0C, 0x0C, 0x0C, 0x1E, 0x00 },
    /* 0x6D m     */ { 0x00, 0x00, 0x33, 0x7F, 0x7F, 0x6B, 0x63, 0x00 },
    /* 0x6E n     */ { 0x00, 0x00, 0x1F, 0x33, 0x33, 0x33, 0x33, 0x00 },
    /* 0x6F o     */ { 0x00, 0x00, 0x1E, 0x33, 0x33, 0x33, 0x1E, 0x00 },
    /* 0x70 p     */ { 0x00, 0x00, 0x3B, 0x66, 0x66, 0x3E, 0x06, 0x0F },
    /* 0x71 q     */ { 0x00, 0x00, 0x6E, 0x33, 0x33, 0x3E, 0x30, 0x78 },
    /* 0x72 r     */ { 0x00, 0x00, 0x3B, 0x6E, 0x66, 0x06, 0x0F, 0x00 },
    /* 0x73 s     */ { 0x00, 0x00, 0x3E, 0x03, 0x1E, 0x30, 0x1F, 0x00 },
    /* 0x74 t     */ { 0x08, 0x0C, 0x3E, 0x0C, 0x0C, 0x2C, 0x18, 0x00 },
    /* 0x75 u     */ { 0x00, 0x00, 0x33, 0x33, 0x33, 0x33, 0x6E, 0x00 },
    /* 0x76 v     */ { 0x00, 0x00, 0x33, 0x33, 0x33, 0x1E, 0x0C, 0x00 },
    /* 0x77 w     */ { 0x00, 0x00, 0x63, 0x6B, 0x7F, 0x7F, 0x36, 0x00 },
    /* 0x78 x     */ { 0x00, 0x00, 0x63, 0x36, 0x1C, 0x36, 0x63, 0x00 },
    /* 0x79 y     */ { 0x00, 0x00, 0x33, 0x33, 0x33, 0x3E, 0x30, 0x1F },
    /* 0x7A z     */ { 0x00, 0x00, 0x3F, 0x19, 0x0C, 0x26, 0x3F, 0x00 },
    /* 0x7B {     */ { 0x38, 0x0C, 0x0C, 0x07, 0x0C, 0x0C, 0x38, 0x00 },
    /* 0x7C |     */ { 0x18, 0x18, 0x18, 0x00, 0x18, 0x18, 0x18, 0x00 },
    /* 0x7D }     */ { 0x07, 0x0C, 0x0C, 0x38, 0x0C, 0x0C, 0x07, 0x00 },
    /* 0x7E ~     */ { 0x6E, 0x3B, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    /* 0x7F DEL   */ { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
};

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

/* Gives a fresh STREAM context the buffer its mode asks for. Reached only
 * through gfx_open_moded(): an app that opens in STREAM never links it, nor the
 * band allocator behind it. */
static inline __attribute__((always_inline)) bool mode_setup(gfx_ctx_t *c, gfx_mode_t req, bool fb, int err_buf)
{
    if (req == GFX_MODE_AUTO) {
        if (fb) c->fb_auto = true;
        else    req = GFX_MODE_BANDED;
    }
    if (req == GFX_MODE_BUFFERED) {
        size_t n = (size_t)c->width * c->height * sizeof(uint16_t);
        c->buf = malloc(n);
        if (!c->buf) { s_gfx_last_error = err_buf; return false; }
        memset(c->buf, 0, n);
        c->mode = GFX_MODE_BUFFERED;
        bind_buf(c);
    } else if (req == GFX_MODE_BANDED) {
        c->banded_req = true;
        if (band_alloc(c, default_band_h(c->width, c->height))) c->mode = GFX_MODE_BANDED;
    }
    return true;
}

static inline __attribute__((always_inline))
gfx_ctx_t *ctx_make(gfx_backend_t be, uint16_t w, uint16_t h, gfx_mode_t req,
                    bool setup, bool fb, int err_ctx, int err_buf)
{
    gfx_ctx_t *c = malloc(sizeof(*c));
    if (!c) { s_gfx_last_error = err_ctx; return NULL; }
    memset(c, 0, sizeof(*c));
    c->backend = be;
    c->width   = w;
    c->height  = h;
    c->mode    = GFX_MODE_STREAM;
    clip_reset(c);
    if (setup && !mode_setup(c, req, fb, err_buf)) { free(c); return NULL; }
    return c;
}

/* Inlined into its two callers with a constant `setup`, so the STREAM copy has no
 * trace of the buffer and band code. */
static inline __attribute__((always_inline)) gfx_ctx_t *open_backend(gfx_mode_t mode, bool setup)
{
    s_gfx_last_error = 0;

    gfx_backend_t be = GFX_BACKEND_FB0;
    uint16_t w = 0, h = 0;
    disp_ctx_t *disp = NULL;
    int err_ctx = 2, err_buf = 3;

    /* Tier B: kernel PSRAM framebuffer */
    int fd = GFX_HAS_FB0 ? open("/dev/fb0", O_RDWR) : -1;
    if (fd >= 0) {
        fb_info_t info;
        if (ioctl(fd, FB_GET_INFO, &info) == 0) {
            w = info.width;
            h = info.height;
        } else {
            s_gfx_last_error = 1;
            close(fd);
            fd = -1;
        }
    }

    /* Tier A: chip-agnostic SDK display via libdisp */
    if (fd < 0) {
        disp = GFX_HAS_DISP ? disp_open() : NULL;
        if (!disp) {
            if (s_gfx_last_error == 0) s_gfx_last_error = 4;
            return NULL;
        }
        be = GFX_BACKEND_DISP;
        w = disp_width(disp);
        h = disp_height(disp);
        err_ctx = 5;
        err_buf = 6;
    }

    gfx_ctx_t *ctx = ctx_make(be, w, h, mode, setup, fd >= 0, err_ctx, err_buf);
    if (!ctx) {
        if (fd >= 0) close(fd); else if (GFX_HAS_DISP) disp_close(disp);
        return NULL;
    }
    if (fd >= 0) ctx->fd = fd; else ctx->disp = disp;
    return ctx;
}

gfx_ctx_t *gfx_open_stream(void)
{
    return open_backend(GFX_MODE_STREAM, false);
}

gfx_ctx_t *gfx_open_moded(gfx_mode_t mode)
{
    return open_backend(mode, true);
}

gfx_ctx_t *gfx_open(void) { return gfx_open_moded(GFX_MODE_BUFFERED); }

void gfx_close(gfx_ctx_t *ctx)
{
    if (!ctx) return;
    if (IS_FB0(ctx))
        close(ctx->fd);
    else if (IS_DISP(ctx))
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
    if (IS_DISP(c)) {
        disp_write_area(c->disp, (uint16_t)x, (uint16_t)y,
                                  (uint16_t)w, (uint16_t)h, pixels);
    } else if (GFX_HAS_FB0) {
        /* FB0: one SET_POS + write PER ROW. fb_write memcpys linearly into
         * the framebuffer at a byte offset (the kernel's fb0 driver), so a single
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
    /* A panel the app drives fills the rectangle in one window. */
    if (IS_DISP(ctx) &&
        disp_fill_area(ctx->disp, (uint16_t)x1, (uint16_t)y1, (uint16_t)rw,
                       (uint16_t)(y2 - y1), color) == 0)
        return;
#ifdef GFX_ROW_FITS_PIECE
    /* STREAM: compose one row of the colour (rw pixels), write rh times. */
    uint16_t row[GFX_ROW_PIECE_PX];
    if (rw > GFX_ROW_PIECE_PX) return;
    for (int i = 0; i < rw; i++) row[i] = color;
    for (int yy = y1; yy < y2; yy++)
        stream_write_area(ctx, x1, yy, rw, 1, row);
#else
    /* STREAM: compose one piece of the colour, write it across each row. */
    uint16_t row[GFX_ROW_PIECE_PX];
    for (int i = 0; i < GFX_ROW_PIECE_PX && i < rw; i++) row[i] = color;
    for (int yy = y1; yy < y2; yy++)
        for (int xx = x1; xx < x2; xx += GFX_ROW_PIECE_PX)
            stream_write_area(ctx, xx, yy,
                              x2 - xx < GFX_ROW_PIECE_PX ? x2 - xx : GFX_ROW_PIECE_PX, 1, row);
#endif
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

/* A run of glyphs on one row goes out as one rectangle: on a panel every blit is a
 * window command and its own SPI writes, which cost more than the pixels. */
#define GFX_TEXT_RUN 4

void gfx_text(gfx_ctx_t *ctx, int x, int y,
              const char *s, uint16_t fg, uint16_t bg)
{
    if (!ctx || !s) return;
    int cx = x, cy = y;
    uint16_t run[GFX_TEXT_RUN * GFX_FONT_W * GFX_FONT_H];

    while (*s) {
        if (*s == '\n') { cx = x; cy += GFX_FONT_H; s++; continue; }
        int n = 0;
        bool wrap = false;
        while (n < GFX_TEXT_RUN && s[n] && s[n] != '\n' && !wrap) {
            n++;
            wrap = cx + (n + 1) * GFX_FONT_W > ctx->width;
        }
        int w = n * GFX_FONT_W;
        for (int i = 0; i < w * GFX_FONT_H; i++) {
            unsigned g = (unsigned char)s[(i % w) / GFX_FONT_W] - 32u;
            if (g > 95u) g = '?' - 32u;
            run[i] = ((font8x8_basic[g][i / w] >> (i % GFX_FONT_W)) & 1) ? fg : bg;
        }
        /* A run outside the clip is skipped before it is blitted: a banded frame
         * replays the whole draw list once per band. */
        if (cx + w > ctx->cx1 && cx < ctx->cx2 &&
            cy + GFX_FONT_H > ctx->cy1 && cy < ctx->cy2)
            gfx_blit(ctx, cx, cy, w, GFX_FONT_H, run);
        s += n;
        cx += w;
        if (wrap) { cx = x; cy += GFX_FONT_H; }
    }
}

void gfx_text_scaled(gfx_ctx_t *ctx, int x, int y,
                     const char *s, uint16_t fg, uint16_t bg, int scale)
{
    if (scale <= 1) {
        gfx_text(ctx, x, y, s, fg, bg);
        return;
    }
    if (!ctx || !s) return;
    if (scale > GFX_TEXT_SCALE_MAX) scale = GFX_TEXT_SCALE_MAX;
    int cell = GFX_FONT_W * scale;
    int cx = x, cy = y;
    uint16_t row[GFX_FONT_W * GFX_TEXT_SCALE_MAX];

    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '\n') { cx = x; cy += cell; continue; }
        if (c < 32 || c > 127) c = '?';
        if (cx + cell > ctx->cx1 && cx < ctx->cx2 &&
            cy + cell > ctx->cy1 && cy < ctx->cy2) {
            const uint8_t *glyph = font8x8_basic[c - 32];
            for (int gy = 0; gy < GFX_FONT_H; gy++) {
                for (int i = 0; i < cell; i++)
                    row[i] = ((glyph[gy] >> (i / scale)) & 1) ? fg : bg;
                for (int r = 0; r < scale; r++)
                    gfx_blit(ctx, cx, cy + gy * scale + r, cell, 1, row);
            }
        }
        cx += cell;
        if (cx + cell > ctx->width) { cx = x; cy += cell; }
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
        if (IS_FB0(ctx) && !ctx->in_frame)
            ioctl(ctx->fd, FB_FLUSH, NULL);
        return;
    }
    /* BUFFERED: push the whole back-buffer. */
    size_t total = (size_t)ctx->width * ctx->height * sizeof(uint16_t);
    if (IS_FB0(ctx)) {
        fb_pos_t pos = { .x = 0, .y = 0 };
        ioctl(ctx->fd, FB_SET_POS, &pos);
        write(ctx->fd, ctx->buf, total);
        ioctl(ctx->fd, FB_FLUSH, NULL);
    } else if (IS_DISP(ctx)) {
        disp_write_area(ctx->disp, 0, 0, ctx->width, ctx->height, ctx->buf);
    }
}

void gfx_region(gfx_ctx_t *ctx, int x, int y, int w, int h)
{
    if (!ctx || ctx->in_frame) return;
    if (!IS_FB0(ctx) && !(ctx->buf && IS_DISP(ctx))) return;
    int x1 = x < 0 ? 0 : x, y1 = y < 0 ? 0 : y;
    int x2 = x + w > ctx->width ? ctx->width : x + w;
    int y2 = y + h > ctx->height ? ctx->height : y + h;
    if (x1 >= x2 || y1 >= y2) return;
    if (IS_DISP(ctx)) {   /* whole rows: they are contiguous in the buffer, one window for all of them */
        disp_write_area(ctx->disp, 0, (uint16_t)y1, ctx->width, (uint16_t)(y2 - y1),
                        ctx->buf + (size_t)y1 * ctx->width);
        return;
    }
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
    } else if (IS_FB0(c)) {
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
