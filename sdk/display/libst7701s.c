/*
 * libst7701s: the libdisp backend of a board whose panel is a MIPI-DSI ST7701S.
 *
 * That panel is reached only through the kernel's /dev/fb0 (libgfx opens it before it
 * considers libdisp), so there is no userspace panel driver to link. libdisp.c still
 * dispatches through `duneos_disp_ops`, and the `display` capability resolves
 * lib<display.driver>.c, so this file exists to give the symbol a body that says
 * "no userspace display" and nothing more.
 */
#include "duneos/disp.h"

#include <stddef.h>

static disp_ctx_t *none_open(void)
{
    return NULL;
}

static uint16_t none_size(const disp_ctx_t *ctx)
{
    (void)ctx;
    return 0;
}

static void none_write_area(disp_ctx_t *ctx, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                            const uint16_t *pixels)
{
    (void)ctx; (void)x; (void)y; (void)w; (void)h; (void)pixels;
}

static void none_close(disp_ctx_t *ctx)
{
    (void)ctx;
}

const disp_backend_ops_t duneos_disp_ops = {
    .open       = none_open,
    .width      = none_size,
    .height     = none_size,
    .write_area = none_write_area,
    .close      = none_close,
};
