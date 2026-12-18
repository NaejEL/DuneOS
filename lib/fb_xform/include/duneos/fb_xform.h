#pragma once

/*
 * fb_xform: the one place the logical-to-panel coordinate transform of a rotated
 * framebuffer is written.
 *
 * /dev/fb0 is the "logical" screen apps draw on. A panel whose native scan order
 * is another orientation (a portrait MIPI-DSI panel under a landscape fb0, or the same panel in a board
 * that never turns it: rotation 0 is the identity) shows
 * that screen turned by `rot` clockwise quarter turns: the logical image rotated
 * clockwise by 90 * rot degrees is the panel image. board.yaml's display.rotation
 * is `rot`, and this unit is its only consumer in the kernel.
 *
 * The touch controller reports in panel coordinates; fbx_point_to_logical() is the
 * inverse the touch slice composes with its own swap and mirror.
 *
 * Pure C: no SDK header, no allocation, no I/O.
 */

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint16_t x, y, w, h;
} fbx_rect_t;

typedef struct {
    uint16_t lw, lh;    /* logical screen (fb0) */
    uint16_t pw, ph;    /* panel, in its native scan order */
    uint8_t  rot;       /* clockwise quarter turns, 0..3 */
} fbx_geom_t;

#define FBX_ROT_MAX 3

/* 0, or -EINVAL when lw x lh is not pw x ph turned by `rot` quarter turns. */
int fbx_geom_init(fbx_geom_t *g, uint16_t lw, uint16_t lh, uint16_t pw, uint16_t ph,
                  uint8_t rot);

/* A logical point (x < lw, y < lh) as the panel pixel that shows it. */
void fbx_point_to_panel(const fbx_geom_t *g, uint16_t x, uint16_t y,
                        uint16_t *px, uint16_t *py);

/* The inverse: a panel pixel as the logical point it shows. */
void fbx_point_to_logical(const fbx_geom_t *g, uint16_t px, uint16_t py,
                          uint16_t *x, uint16_t *y);

/* A logical rectangle (inside lw x lh) as the panel rectangle that shows it. */
fbx_rect_t fbx_rect_to_panel(const fbx_geom_t *g, fbx_rect_t r);

/* The counter-clockwise angle, 0/90/180/270, a rotating engine applies to the
 * logical rectangle to produce its panel rectangle. */
unsigned fbx_ccw_degrees(const fbx_geom_t *g);

/* Software reference: copy the logical rectangle `r` of `src` (lw x lh pixels,
 * row stride lw) into the panel buffer `dst` (pw x ph pixels, row stride pw). */
void fbx_copy_rect(const fbx_geom_t *g, const uint16_t *src, uint16_t *dst, fbx_rect_t r);
