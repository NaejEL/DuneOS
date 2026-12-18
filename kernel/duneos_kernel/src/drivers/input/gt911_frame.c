#include "gt911_frame.h"

#include "duneos/fb_xform.h"

#define STATUS_READY  0x80u
#define STATUS_POINTS_MASK  0x0Fu

void gt911_xform_out_size(const gt911_xform_t *xf, uint16_t *w, uint16_t *h)
{
    *w = xf->swap_xy ? xf->raw_h : xf->raw_w;
    *h = xf->swap_xy ? xf->raw_w : xf->raw_h;
}

void gt911_xform_apply(const gt911_xform_t *xf, uint16_t raw_x, uint16_t raw_y,
                       uint16_t *x, uint16_t *y)
{
    uint16_t rx = raw_x < xf->raw_w ? raw_x : (uint16_t)(xf->raw_w - 1);
    uint16_t ry = raw_y < xf->raw_h ? raw_y : (uint16_t)(xf->raw_h - 1);
    uint16_t w, h;
    gt911_xform_out_size(xf, &w, &h);

    uint16_t ox = xf->swap_xy ? ry : rx;
    uint16_t oy = xf->swap_xy ? rx : ry;
    if (xf->mirror_x) ox = (uint16_t)(w - 1 - ox);
    if (xf->mirror_y) oy = (uint16_t)(h - 1 - oy);
    *x = ox;
    *y = oy;
}

static bool display_geom(const gt911_xform_t *xf, fbx_geom_t *g)
{
    uint16_t pw, ph;
    gt911_xform_out_size(xf, &pw, &ph);
    bool turned = xf->rot & 1;
    return fbx_geom_init(g, turned ? ph : pw, turned ? pw : ph, pw, ph, xf->rot) == 0;
}

void gt911_panel_to_display(const gt911_xform_t *xf, uint16_t *x, uint16_t *y)
{
    fbx_geom_t g;
    if (!display_geom(xf, &g)) return;
    fbx_point_to_logical(&g, *x, *y, x, y);
}

void gt911_display_size(const gt911_xform_t *xf, uint16_t *w, uint16_t *h)
{
    fbx_geom_t g;
    gt911_xform_out_size(xf, w, h);
    if (display_geom(xf, &g)) {
        *w = g.lw;
        *h = g.lh;
    }
}

size_t gt911_frame_bytes(uint8_t status)
{
    unsigned n = status & STATUS_POINTS_MASK;
    if (n < 1) n = 1;
    if (n > GT911_MAX_POINTS) n = GT911_MAX_POINTS;
    return 1 + n * GT911_POINT_BYTES;
}

static int put(input_event_t *out, int n, uint8_t type, uint16_t code, int32_t value)
{
    out[n].time_ms = 0;
    out[n].type    = type;
    out[n].code    = code;
    out[n].value   = value;
    return n + 1;
}

static int release(gt911_track_t *st, input_event_t *out, int n)
{
    st->contact = false;
    n = put(out, n, INPUT_EV_KEY, BTN_TOUCH, INPUT_VAL_RELEASE);
    return put(out, n, INPUT_EV_SYN, SYN_REPORT, 0);
}

int gt911_frame_decode(gt911_track_t *st, const gt911_xform_t *xf,
                       const uint8_t *buf, size_t len,
                       input_event_t *out, bool *clear)
{
    *clear = false;
    if (len < 1 || !(buf[0] & STATUS_READY))
        return 0;
    *clear = true;

    unsigned count = buf[0] & STATUS_POINTS_MASK;
    if (count > GT911_MAX_POINTS)
        return 0;
    size_t avail = (len - 1) / GT911_POINT_BYTES;
    if (count > avail)
        count = (unsigned)avail;

    int n = 0;
    if (count == 0)
        return st->contact ? release(st, out, n) : 0;

    const uint8_t *found = 0;
    for (unsigned i = 0; i < count; i++) {
        const uint8_t *p = buf + 1 + i * GT911_POINT_BYTES;
        if (!st->contact || p[0] == st->track) {
            found = p;
            break;
        }
    }
    if (!found)
        return release(st, out, n);

    uint16_t rx = (uint16_t)(found[1] | (found[2] << 8));
    uint16_t ry = (uint16_t)(found[3] | (found[4] << 8));
    uint16_t x, y;
    gt911_xform_apply(xf, rx, ry, &x, &y);
    gt911_panel_to_display(xf, &x, &y);

    if (!st->contact) {
        st->contact = true;
        st->track   = found[0];
        st->x = x;
        st->y = y;
        n = put(out, n, INPUT_EV_KEY, BTN_TOUCH, INPUT_VAL_PRESS);
        n = put(out, n, INPUT_EV_ABS, ABS_X, x);
        n = put(out, n, INPUT_EV_ABS, ABS_Y, y);
        return put(out, n, INPUT_EV_SYN, SYN_REPORT, 0);
    }

    if (x != st->x) {
        st->x = x;
        n = put(out, n, INPUT_EV_ABS, ABS_X, x);
    }
    if (y != st->y) {
        st->y = y;
        n = put(out, n, INPUT_EV_ABS, ABS_Y, y);
    }
    return n ? put(out, n, INPUT_EV_SYN, SYN_REPORT, 0) : 0;
}
