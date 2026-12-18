/*
 * gt911_frame.c, the shipped decoder: raw register bytes in, evdev events out.
 * Every frame is built in the test body from the datasheet layout of 0x814E.
 */

#include <string.h>

#include "gt911_frame.h"
#include "tassert.h"

#define W 480
#define H 800

static gt911_xform_t plain(void)
{
    gt911_xform_t xf = { .raw_w = W, .raw_h = H };
    return xf;
}

/* status byte, then one 8-byte record per point */
static size_t frame(uint8_t *buf, uint8_t status, int n, const uint16_t (*pts)[3])
{
    memset(buf, 0, GT911_READ_MAX);
    buf[0] = status;
    for (int i = 0; i < n; i++) {
        uint8_t *p = buf + 1 + i * GT911_POINT_BYTES;
        p[0] = (uint8_t)pts[i][0];
        p[1] = (uint8_t)(pts[i][1] & 0xff);
        p[2] = (uint8_t)(pts[i][1] >> 8);
        p[3] = (uint8_t)(pts[i][2] & 0xff);
        p[4] = (uint8_t)(pts[i][2] >> 8);
    }
    return 1 + (size_t)n * GT911_POINT_BYTES;
}

static int decode(gt911_track_t *st, const gt911_xform_t *xf, uint8_t status,
                  int n, const uint16_t (*pts)[3], input_event_t *ev, bool *clear)
{
    uint8_t buf[GT911_READ_MAX];
    size_t len = frame(buf, status, n, pts);
    if (len < GT911_READ_FIRST) len = GT911_READ_FIRST;
    return gt911_frame_decode(st, xf, buf, len, ev, clear);
}

static int is(const input_event_t *e, uint8_t type, uint16_t code, int32_t value)
{
    return e->type == type && e->code == code && e->value == value;
}

static void case_not_ready(void)
{
    gt911_track_t st = {0};
    gt911_xform_t xf = plain();
    input_event_t ev[GT911_FRAME_EVENTS];
    bool clear = true;
    const uint16_t pts[1][3] = { { 0, 10, 20 } };
    CHECK_INT(decode(&st, &xf, 0x01, 1, pts, ev, &clear), 0);
    CHECK(!clear);
    CHECK(!st.contact);
}

static void case_press_move_release(void)
{
    gt911_track_t st = {0};
    gt911_xform_t xf = plain();
    input_event_t ev[GT911_FRAME_EVENTS];
    bool clear = false;

    const uint16_t a[1][3] = { { 3, 100, 200 } };
    CHECK_INT(decode(&st, &xf, 0x81, 1, a, ev, &clear), 4);
    CHECK(clear);
    CHECK(is(&ev[0], INPUT_EV_KEY, BTN_TOUCH, INPUT_VAL_PRESS));
    CHECK(is(&ev[1], INPUT_EV_ABS, ABS_X, 100));
    CHECK(is(&ev[2], INPUT_EV_ABS, ABS_Y, 200));
    CHECK(is(&ev[3], INPUT_EV_SYN, SYN_REPORT, 0));

    CHECK_INT(decode(&st, &xf, 0x81, 1, a, ev, &clear), 0);
    CHECK(clear);

    const uint16_t bx[1][3] = { { 3, 150, 200 } };
    CHECK_INT(decode(&st, &xf, 0x81, 1, bx, ev, &clear), 2);
    CHECK(is(&ev[0], INPUT_EV_ABS, ABS_X, 150));
    CHECK(is(&ev[1], INPUT_EV_SYN, SYN_REPORT, 0));

    const uint16_t by[1][3] = { { 3, 150, 300 } };
    CHECK_INT(decode(&st, &xf, 0x81, 1, by, ev, &clear), 2);
    CHECK(is(&ev[0], INPUT_EV_ABS, ABS_Y, 300));

    const uint16_t both[1][3] = { { 3, 151, 301 } };
    CHECK_INT(decode(&st, &xf, 0x81, 1, both, ev, &clear), 3);
    CHECK(is(&ev[0], INPUT_EV_ABS, ABS_X, 151));
    CHECK(is(&ev[1], INPUT_EV_ABS, ABS_Y, 301));
    CHECK(is(&ev[2], INPUT_EV_SYN, SYN_REPORT, 0));

    CHECK_INT(decode(&st, &xf, 0x80, 0, NULL, ev, &clear), 2);
    CHECK(clear);
    CHECK(is(&ev[0], INPUT_EV_KEY, BTN_TOUCH, INPUT_VAL_RELEASE));
    CHECK(is(&ev[1], INPUT_EV_SYN, SYN_REPORT, 0));
    CHECK(!st.contact);

    CHECK_INT(decode(&st, &xf, 0x80, 0, NULL, ev, &clear), 0);
    CHECK(clear);
}

static void case_too_many_points(void)
{
    gt911_track_t st = {0};
    gt911_xform_t xf = plain();
    input_event_t ev[GT911_FRAME_EVENTS];
    bool clear = false;
    const uint16_t pts[1][3] = { { 0, 10, 20 } };
    CHECK_INT(decode(&st, &xf, 0x86, 1, pts, ev, &clear), 0);
    CHECK(clear);
    CHECK(!st.contact);
}

static void case_multi_touch_follows_first_track(void)
{
    gt911_track_t st = {0};
    gt911_xform_t xf = plain();
    input_event_t ev[GT911_FRAME_EVENTS];
    bool clear = false;

    const uint16_t one[1][3] = { { 4, 50, 60 } };
    CHECK_INT(decode(&st, &xf, 0x81, 1, one, ev, &clear), 4);

    /* a second finger arrives first in the list: the reported track stays 4 */
    const uint16_t two[2][3] = { { 7, 300, 300 }, { 4, 55, 60 } };
    CHECK_INT(decode(&st, &xf, 0x82, 2, two, ev, &clear), 2);
    CHECK(is(&ev[0], INPUT_EV_ABS, ABS_X, 55));

    /* the second finger alone does not move the contact */
    const uint16_t other[1][3] = { { 7, 310, 310 } };
    CHECK_INT(decode(&st, &xf, 0x81, 1, other, ev, &clear), 2);
    CHECK(is(&ev[0], INPUT_EV_KEY, BTN_TOUCH, INPUT_VAL_RELEASE));
    CHECK(!st.contact);
}

static void case_bytes_needed(void)
{
    CHECK_INT(gt911_frame_bytes(0x00), GT911_READ_FIRST);
    CHECK_INT(gt911_frame_bytes(0x81), GT911_READ_FIRST);
    CHECK_INT(gt911_frame_bytes(0x83), 1 + 3 * GT911_POINT_BYTES);
    CHECK_INT(gt911_frame_bytes(0x85), GT911_READ_MAX);
    CHECK_INT(gt911_frame_bytes(0x8f), GT911_READ_MAX);
}

static void case_transform_corners(void)
{
    for (int flags = 0; flags < 8; flags++) {
        gt911_xform_t xf = { .raw_w = W, .raw_h = H,
                             .swap_xy = flags & 1, .mirror_x = flags & 2,
                             .mirror_y = flags & 4 };
        uint16_t w, h;
        gt911_xform_out_size(&xf, &w, &h);
        CHECK_INT(w, xf.swap_xy ? H : W);
        CHECK_INT(h, xf.swap_xy ? W : H);

        const uint16_t raw[4][2] = { { 0, 0 }, { W - 1, 0 }, { 0, H - 1 }, { W - 1, H - 1 } };
        for (int c = 0; c < 4; c++) {
            int rx = raw[c][0], ry = raw[c][1];
            int ex = xf.swap_xy ? ry : rx, ey = xf.swap_xy ? rx : ry;
            if (xf.mirror_x) ex = w - 1 - ex;
            if (xf.mirror_y) ey = h - 1 - ey;
            uint16_t x, y;
            gt911_xform_apply(&xf, (uint16_t)rx, (uint16_t)ry, &x, &y);
            CHECK_INT(x, ex);
            CHECK_INT(y, ey);
            CHECK(x < w && y < h);
        }
    }
}

static void case_transform_is_applied_in_decode(void)
{
    gt911_track_t st = {0};
    gt911_xform_t xf = plain();
    xf.mirror_y = true;
    input_event_t ev[GT911_FRAME_EVENTS];
    bool clear;
    const uint16_t p[1][3] = { { 0, 10, 0 } };
    CHECK_INT(decode(&st, &xf, 0x81, 1, p, ev, &clear), 4);
    CHECK(is(&ev[2], INPUT_EV_ABS, ABS_Y, H - 1));
}

static void case_display_rotation(void)
{
    /* Panel 480x800. rot 0 is the identity; the other three present the
     * panel-native point in the /dev/fb0 frame, whose size turns with odd rot. */
    const struct { uint8_t rot; uint16_t lw, lh;
                   uint16_t px, py, ex, ey; } c[] = {
        { 0, 480, 800,   0,   0,   0,   0 },
        { 0, 480, 800, 479, 799, 479, 799 },
        { 1, 800, 480,   0,   0,   0, 479 },
        { 1, 800, 480, 479,   0,   0,   0 },
        { 1, 800, 480,   0, 799, 799, 479 },
        { 2, 480, 800,   0,   0, 479, 799 },
        { 2, 480, 800, 479, 799,   0,   0 },
        { 3, 800, 480,   0,   0, 799,   0 },
        { 3, 800, 480, 479,   0, 799, 479 },
    };
    for (unsigned i = 0; i < sizeof(c) / sizeof(c[0]); i++) {
        gt911_xform_t xf = plain();
        xf.rot = c[i].rot;
        uint16_t w, h;
        gt911_display_size(&xf, &w, &h);
        CHECK_INT(w, c[i].lw);
        CHECK_INT(h, c[i].lh);
        uint16_t x = c[i].px, y = c[i].py;
        gt911_panel_to_display(&xf, &x, &y);
        CHECK_INT(x, c[i].ex);
        CHECK_INT(y, c[i].ey);
    }

    gt911_xform_t xf = plain();
    xf.rot = 4;   /* out of range: the seam leaves the point alone */
    uint16_t x = 10, y = 20;
    gt911_panel_to_display(&xf, &x, &y);
    CHECK_INT(x, 10);
    CHECK_INT(y, 20);
}

static void case_rotation_is_applied_in_decode(void)
{
    gt911_track_t st = {0};
    gt911_xform_t xf = plain();
    xf.rot = 1;
    input_event_t ev[GT911_FRAME_EVENTS];
    bool clear;
    const uint16_t p[1][3] = { { 0, 0, 0 } };
    CHECK_INT(decode(&st, &xf, 0x81, 1, p, ev, &clear), 4);
    CHECK(is(&ev[1], INPUT_EV_ABS, ABS_X, 0));
    CHECK(is(&ev[2], INPUT_EV_ABS, ABS_Y, W - 1));
}

static void case_clear_whenever_ready(void)
{
    gt911_xform_t xf = plain();
    input_event_t ev[GT911_FRAME_EVENTS];
    const uint16_t p[1][3] = { { 0, 10, 20 } };
    for (unsigned status = 0x80; status <= 0x8f; status++) {
        gt911_track_t st = {0};
        bool clear = false;
        decode(&st, &xf, (uint8_t)status, 1, p, ev, &clear);
        CHECK(clear);
    }
}

int main(void)
{
    case_not_ready();
    case_press_move_release();
    case_too_many_points();
    case_multi_touch_follows_first_track();
    case_bytes_needed();
    case_transform_corners();
    case_transform_is_applied_in_decode();
    case_display_rotation();
    case_rotation_is_applied_in_decode();
    case_clear_whenever_ready();
    return t_report("test_gt911_frame");
}
