#pragma once

/*
 * libgfx internals shared by gfx.c and gfx_alpha.c: the context and the
 * accessors to the buffer a primitive lands in. Not part of the SDK surface.
 */

#include "duneos/gfx.h"
#include "duneos/disp.h"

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

static inline void clip_reset(gfx_ctx_t *c)
{
    c->cx1 = 0; c->cy1 = 0; c->cx2 = c->width; c->cy2 = c->height;
}

static inline void bind_buf(gfx_ctx_t *c)
{
    c->dst = c->buf;
    c->dst_stride = c->width;
    c->dst_x0 = 0;
    c->dst_y0 = 0;
}

static inline uint16_t *pix(const gfx_ctx_t *c, int x, int y)
{
    return c->dst + (size_t)(y - c->dst_y0) * c->dst_stride + (x - c->dst_x0);
}

static inline bool clip_rect(const gfx_ctx_t *c, int *x1, int *y1, int *x2, int *y2)
{
    if (*x1 < c->cx1) *x1 = c->cx1;
    if (*y1 < c->cy1) *y1 = c->cy1;
    if (*x2 > c->cx2) *x2 = c->cx2;
    if (*y2 > c->cy2) *y2 = c->cy2;
    return *x1 < *x2 && *y1 < *y2;
}

