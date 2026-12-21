#include "duneos/fb_xform.h"

#include <errno.h>

int fbx_geom_init(fbx_geom_t *g, uint16_t lw, uint16_t lh, uint16_t pw, uint16_t ph,
                  uint8_t rot)
{
    if (!g || rot > FBX_ROT_MAX || !lw || !lh || !pw || !ph)
        return -EINVAL;
    bool turned = rot & 1;
    if ((turned ? lh : lw) != pw || (turned ? lw : lh) != ph)
        return -EINVAL;
    g->lw = lw; g->lh = lh; g->pw = pw; g->ph = ph; g->rot = rot;
    return 0;
}

void fbx_point_to_panel(const fbx_geom_t *g, uint16_t x, uint16_t y,
                        uint16_t *px, uint16_t *py)
{
    switch (g->rot) {
    case 1:  *px = (uint16_t)(g->lh - 1 - y); *py = x;                          break;
    case 2:  *px = (uint16_t)(g->lw - 1 - x); *py = (uint16_t)(g->lh - 1 - y);  break;
    case 3:  *px = y;                         *py = (uint16_t)(g->lw - 1 - x);  break;
    default: *px = x;                         *py = y;                          break;
    }
}

void fbx_point_to_logical(const fbx_geom_t *g, uint16_t px, uint16_t py,
                          uint16_t *x, uint16_t *y)
{
    switch (g->rot) {
    case 1:  *x = py;                         *y = (uint16_t)(g->lh - 1 - px);  break;
    case 2:  *x = (uint16_t)(g->lw - 1 - px); *y = (uint16_t)(g->lh - 1 - py);  break;
    case 3:  *x = (uint16_t)(g->lw - 1 - py); *y = px;                          break;
    default: *x = px;                         *y = py;                          break;
    }
}

fbx_rect_t fbx_rect_to_panel(const fbx_geom_t *g, fbx_rect_t r)
{
    uint16_t ax, ay, bx, by;
    fbx_point_to_panel(g, r.x, r.y, &ax, &ay);
    fbx_point_to_panel(g, (uint16_t)(r.x + r.w - 1), (uint16_t)(r.y + r.h - 1), &bx, &by);
    fbx_rect_t out;
    out.x = ax < bx ? ax : bx;
    out.y = ay < by ? ay : by;
    out.w = (uint16_t)((ax < bx ? bx - ax : ax - bx) + 1);
    out.h = (uint16_t)((ay < by ? by - ay : ay - by) + 1);
    return out;
}

unsigned fbx_ccw_degrees(const fbx_geom_t *g)
{
    return (360u - 90u * g->rot) % 360u;
}

void fbx_copy_rect(const fbx_geom_t *g, const uint16_t *src, uint16_t *dst, fbx_rect_t r)
{
    for (uint16_t j = 0; j < r.h; j++) {
        for (uint16_t i = 0; i < r.w; i++) {
            uint16_t x = (uint16_t)(r.x + i), y = (uint16_t)(r.y + j), px, py;
            fbx_point_to_panel(g, x, y, &px, &py);
            dst[(uint32_t)py * g->pw + px] = src[(uint32_t)y * g->lw + x];
        }
    }
}
