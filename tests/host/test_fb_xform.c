/*
 * PORT-P4-03: the logical-to-panel transform of a rotated /dev/fb0
 * (lib/fb_xform), with hand-computed positions at 800x480 over a 480x800 panel.
 * Also pins the /dev/fb0 ioctl ABI: the FB_* values and the struct layouts.
 */
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "duneos/fb_xform.h"
#include "duneos/fb_ioctl.h"
#include "tassert.h"

_Static_assert(FB_GET_INFO == 0x01 && FB_SET_POS == 0x02 &&
               FB_FLUSH == 0x03 && FB_FLUSH_RECT == 0x04, "fb ioctl numbers");
_Static_assert(sizeof(fb_info_t) == 8 && offsetof(fb_info_t, width) == 0 &&
               offsetof(fb_info_t, height) == 2 && offsetof(fb_info_t, bpp) == 4 &&
               offsetof(fb_info_t, stride) == 6, "fb_info_t layout");
_Static_assert(sizeof(fb_pos_t) == 4 && sizeof(fb_rect_t) == 8, "fb_pos_t / fb_rect_t layout");

#define LW 800
#define LH 480

typedef struct { uint16_t x, y; } pt_t;

static fbx_geom_t geom(unsigned rot)
{
    fbx_geom_t g;
    bool turned = rot & 1;
    CHECK_INT(fbx_geom_init(&g, LW, LH, turned ? LH : LW, turned ? LW : LH, (uint8_t)rot), 0);
    return g;
}

static void check_rect(fbx_rect_t got, uint16_t x, uint16_t y, uint16_t w, uint16_t h)
{
    CHECK_INT(got.x, x); CHECK_INT(got.y, y); CHECK_INT(got.w, w); CHECK_INT(got.h, h);
}

static void check_point(const fbx_geom_t *g, uint16_t x, uint16_t y, uint16_t ex, uint16_t ey)
{
    uint16_t px = 0xFFFF, py = 0xFFFF, bx = 0xFFFF, by = 0xFFFF;
    fbx_point_to_panel(g, x, y, &px, &py);
    CHECK_INT(px, ex);
    CHECK_INT(py, ey);
    fbx_point_to_logical(g, px, py, &bx, &by);
    CHECK_INT(bx, x);
    CHECK_INT(by, y);
}

/* Expected panel position of (0,0) (799,0) (0,479) (799,479) and the centre (400,240). */
static const pt_t k_points[4][5] = {
    { {0, 0},     {799, 0},   {0, 479},   {799, 479}, {400, 240} },
    { {479, 0},   {479, 799}, {0, 0},     {0, 799},   {239, 400} },
    { {799, 479}, {0, 479},   {799, 0},   {0, 0},     {399, 239} },
    { {0, 799},   {0, 0},     {479, 799}, {479, 0},   {240, 399} },
};
static const pt_t k_logical[5] = { {0, 0}, {799, 0}, {0, 479}, {799, 479}, {400, 240} };

static void test_corners_and_centre_for_every_rotation(void)
{
    for (unsigned r = 0; r < 4; r++) {
        fbx_geom_t g = geom(r);
        for (int i = 0; i < 5; i++)
            check_point(&g, k_logical[i].x, k_logical[i].y, k_points[r][i].x, k_points[r][i].y);
    }
}

static void test_rectangles(void)
{
    fbx_geom_t g0 = geom(0), g1 = geom(1), g2 = geom(2), g3 = geom(3);
    fbx_rect_t full = { 0, 0, LW, LH };
    check_rect(fbx_rect_to_panel(&g0, full), 0, 0, 800, 480);
    check_rect(fbx_rect_to_panel(&g1, full), 0, 0, 480, 800);
    check_rect(fbx_rect_to_panel(&g2, full), 0, 0, 800, 480);
    check_rect(fbx_rect_to_panel(&g3, full), 0, 0, 480, 800);

    for (int c = 0; c < 4; c++) {                         /* 1x1 at each corner */
        fbx_rect_t one = { k_logical[c].x, k_logical[c].y, 1, 1 };
        for (unsigned r = 0; r < 4; r++) {
            fbx_geom_t g = geom(r);
            check_rect(fbx_rect_to_panel(&g, one), k_points[r][c].x, k_points[r][c].y, 1, 1);
        }
    }

    fbx_rect_t edge = { 700, 400, 100, 80 };              /* touches the right and bottom edges */
    check_rect(fbx_rect_to_panel(&g0, edge), 700, 400, 100, 80);
    check_rect(fbx_rect_to_panel(&g1, edge), 0, 700, 80, 100);
    check_rect(fbx_rect_to_panel(&g2, edge), 0, 0, 100, 80);
    check_rect(fbx_rect_to_panel(&g3, edge), 400, 0, 80, 100);

    fbx_rect_t odd = { 3, 5, 7, 11 };
    check_rect(fbx_rect_to_panel(&g0, odd), 3, 5, 7, 11);
    check_rect(fbx_rect_to_panel(&g1, odd), 464, 3, 11, 7);
    check_rect(fbx_rect_to_panel(&g2, odd), 790, 464, 7, 11);
    check_rect(fbx_rect_to_panel(&g3, odd), 5, 790, 11, 7);
}

static void test_the_engine_angle_is_counter_clockwise(void)
{
    static const unsigned want[4] = { 0, 270, 180, 90 };
    for (unsigned r = 0; r < 4; r++) {
        fbx_geom_t g = geom(r);
        CHECK_INT(fbx_ccw_degrees(&g), want[r]);
    }
}

static void test_geometry_must_be_the_panel_turned(void)
{
    fbx_geom_t g;
    CHECK_INT(fbx_geom_init(&g, 800, 480, 480, 800, 0), -EINVAL);
    CHECK_INT(fbx_geom_init(&g, 800, 480, 800, 480, 1), -EINVAL);
    CHECK_INT(fbx_geom_init(&g, 800, 480, 800, 480, 4), -EINVAL);
    CHECK_INT(fbx_geom_init(&g, 0, 480, 480, 0, 1), -EINVAL);
    CHECK_INT(fbx_geom_init(NULL, 800, 480, 480, 800, 1), -EINVAL);
    CHECK_INT(fbx_geom_init(&g, 800, 480, 480, 800, 3), 0);
    CHECK_INT(g.rot, 3);
}

/* The Guition held portrait: fb0 is the panel as scanned, rotation 0, the identity. The
 * logical top-left is the panel's, no engine angle, and the copy is a straight one. */
static void test_a_portrait_screen_on_its_own_panel_is_the_identity(void)
{
    fbx_geom_t g;
    CHECK_INT(fbx_geom_init(&g, 480, 800, 480, 800, 0), 0);
    CHECK_INT(fbx_ccw_degrees(&g), 0);
    check_point(&g, 0, 0, 0, 0);
    check_point(&g, 479, 0, 479, 0);
    check_point(&g, 0, 799, 0, 799);
    check_point(&g, 479, 799, 479, 799);
    check_point(&g, 123, 456, 123, 456);
    check_rect(fbx_rect_to_panel(&g, (fbx_rect_t){ 10, 20, 30, 40 }), 10, 20, 30, 40);
    CHECK_INT(fbx_geom_init(&g, 480, 800, 800, 480, 0), -EINVAL);
    CHECK_INT(fbx_geom_init(&g, 480, 800, 800, 480, 1), 0);   /* the turned landscape panel */
}

/* Every pixel of the logical screen must come out exactly once, and no byte outside
 * the panel buffer may be touched: the panel sits between two canary regions. */
#define GUARD 64
static uint16_t s_src[LW * LH];
static uint16_t s_arena[GUARD + LW * LH + GUARD];

static void test_the_software_copy_lands_each_pixel_once_inside_the_buffer(void)
{
    for (int i = 0; i < LW * LH; i++) s_src[i] = (uint16_t)(i * 31 + 7);
    for (unsigned r = 0; r < 4; r++) {
        fbx_geom_t g = geom(r);
        for (size_t i = 0; i < sizeof s_arena / sizeof s_arena[0]; i++) s_arena[i] = 0xDEAD;
        uint16_t *panel = s_arena + GUARD;
        fbx_copy_rect(&g, s_src, panel, (fbx_rect_t){ 0, 0, LW, LH });
        for (int i = 0; i < GUARD; i++) {
            CHECK_INT(s_arena[i], 0xDEAD);
            CHECK_INT(s_arena[GUARD + LW * LH + i], 0xDEAD);
        }
        int wrong = 0;
        for (int y = 0; y < LH; y++)
            for (int x = 0; x < LW; x++) {
                uint16_t px, py;
                fbx_point_to_panel(&g, (uint16_t)x, (uint16_t)y, &px, &py);
                if (panel[(size_t)py * g.pw + px] != s_src[(size_t)y * LW + x]) wrong++;
            }
        CHECK_INT(wrong, 0);

        for (size_t i = 0; i < sizeof s_arena / sizeof s_arena[0]; i++) s_arena[i] = 0xDEAD;
        fbx_rect_t part = { 797, 477, 3, 3 };               /* a rect on the bottom-right corner */
        fbx_copy_rect(&g, s_src, panel, part);
        fbx_rect_t on_panel = fbx_rect_to_panel(&g, part);
        int touched = 0, outside = 0;
        for (int y = 0; y < g.ph; y++)
            for (int x = 0; x < g.pw; x++)
                if (panel[(size_t)y * g.pw + x] != 0xDEAD) {
                    touched++;
                    if (x < on_panel.x || x >= on_panel.x + on_panel.w ||
                        y < on_panel.y || y >= on_panel.y + on_panel.h) outside++;
                }
        CHECK_INT(touched, 9);
        CHECK_INT(outside, 0);
        for (int i = 0; i < GUARD; i++) {
            CHECK_INT(s_arena[i], 0xDEAD);
            CHECK_INT(s_arena[GUARD + LW * LH + i], 0xDEAD);
        }
    }
}

int main(void)
{
    test_corners_and_centre_for_every_rotation();
    test_rectangles();
    test_the_engine_angle_is_counter_clockwise();
    test_geometry_must_be_the_panel_turned();
    test_a_portrait_screen_on_its_own_panel_is_the_identity();
    test_the_software_copy_lands_each_pixel_once_inside_the_buffer();
    return t_report("test_fb_xform");
}
