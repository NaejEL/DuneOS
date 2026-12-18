/*
 * libdisp — chip-agnostic display dispatch.
 *
 * Every call forwards to `duneos_disp_ops`, the vtable defined by whichever
 * chip library is linked alongside this file (libst7789.c, libssd1306.c,
 * libili9341.c, …). Adding a new display chip requires zero changes to
 * libdisp.c or to apps — just a new sdk/display/lib<chip>.c that exports
 * `const disp_backend_ops_t duneos_disp_ops`, plus a board.yaml
 * `display.driver: <chip>` so the capability resolver pulls the right
 * source via `capabilities: [display]`.
 *
 * Apps include <duneos/disp.h>; they never see the chip name.
 */

#include "duneos/disp.h"
#include "duneos/shot_ioctl.h"

#include <fcntl.h>
#include <unistd.h>

#define SHOT_NODE "/dev/shot0"

/* SHOTS-01: -1 when the node is refused or absent; the app then runs as before. */
static int s_shot_fd = -1;

static void shot_mirror(uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                        const uint16_t *pixels)
{
    uint32_t armed = 0;
    if (s_shot_fd < 0 || ioctl(s_shot_fd, SHOT_GET_STATE, &armed) != 0 || !armed)
        return;
    shot_area_t area = { x, y, w, h };
    if (ioctl(s_shot_fd, SHOT_SET_AREA, &area) != 0)
        return;
    (void)write(s_shot_fd, pixels, (size_t)w * h * sizeof(uint16_t));
}

disp_ctx_t *disp_open(void)
{
    if (s_shot_fd < 0)
        s_shot_fd = open(SHOT_NODE, O_WRONLY);
    return duneos_disp_ops.open();
}

uint16_t disp_width(const disp_ctx_t *ctx)
{
    return duneos_disp_ops.width(ctx);
}

uint16_t disp_height(const disp_ctx_t *ctx)
{
    return duneos_disp_ops.height(ctx);
}

void disp_write_area(disp_ctx_t *ctx,
                     uint16_t x, uint16_t y,
                     uint16_t w, uint16_t h,
                     const uint16_t *pixels)
{
    duneos_disp_ops.write_area(ctx, x, y, w, h, pixels);
    if (pixels && w && h)
        shot_mirror(x, y, w, h, pixels);
}

int disp_fill_area(disp_ctx_t *ctx, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                   uint16_t color)
{
    /* An armed capture is fed by disp_write_area: the caller draws row by row. */
    uint32_t armed = 0;
    if (!duneos_disp_ops.fill_area ||
        (s_shot_fd >= 0 && ioctl(s_shot_fd, SHOT_GET_STATE, &armed) == 0 && armed))
        return -1;
    return duneos_disp_ops.fill_area(ctx, x, y, w, h, color);
}

void disp_close(disp_ctx_t *ctx)
{
    if (s_shot_fd >= 0) {
        close(s_shot_fd);
        s_shot_fd = -1;
    }
    duneos_disp_ops.close(ctx);
}
