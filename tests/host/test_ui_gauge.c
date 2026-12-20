/*
 * sdk/ui/ui_gauge.c: the placement of the signed bar and the tilt line, and that no
 * widget paints outside the rectangle it was given. The shipped gfx.c, gfx_alpha.c,
 * ui.c, ui_themes.c (through theme_model.c) and ui_gauge.c draw on an offscreen
 * canvas; only file reads and prefs are replaced.
 */
#include <stdint.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>

#include "tassert.h"

#define open           t_open
#define close          t_close
#define clock_gettime  t_clock_gettime
#define ioctl          t_ioctl
#define write          t_write

static int  t_open(const char *path, int flags, ...) { (void)path; (void)flags; return -1; }
static int  t_close(int fd) { (void)fd; return 0; }
static int  t_clock_gettime(clockid_t id, struct timespec *ts) { (void)id; memset(ts, 0, sizeof *ts); return 0; }
__attribute__((noipa)) static int t_ioctl(int fd, unsigned long req, ...) { (void)fd; (void)req; return -1; }
static long t_write(int fd, const void *buf, unsigned long n) { (void)fd; (void)buf; return (long)n; }

#include "../../sdk/display/gfx.c"
#include "../../sdk/display/gfx_alpha.c"
#include "theme_model.c"
#include "../../sdk/ui/ui.c"
#include "../../sdk/ui/ui_gauge.c"

disp_ctx_t *disp_open(void) { return NULL; }
uint16_t disp_width(const disp_ctx_t *c)  { (void)c; return 0; }
uint16_t disp_height(const disp_ctx_t *c) { (void)c; return 0; }
void disp_close(disp_ctx_t *c) { (void)c; }
int disp_fill_area(disp_ctx_t *c, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                   uint16_t color)
{
    (void)c; (void)x; (void)y; (void)w; (void)h; (void)color;
    return -1;
}
void disp_write_area(disp_ctx_t *c, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                     const uint16_t *px) { (void)c; (void)x; (void)y; (void)w; (void)h; (void)px; }
int duneos_pref_get(const char *key, char *out, size_t outsz) { (void)key; (void)out; (void)outsz; return -ENOENT; }
int duneos_pref_set(const char *key, const char *value) { (void)key; (void)value; return 0; }

#define SW 100
#define SH 70

/* Rectangle 41 wide, 21 high at (10, 20): half = 41 / 2 = 20, centre x = 30. */
static const ui_rect_t R = { 10, 20, 41, 21 };

static void extent(const ui_rect_t *r, float v, float vmax, int want_x, int want_w)
{
    int x = -1, w = -1;
    ui_gauge_bar_extent(r, v, vmax, &x, &w);
    CHECK_INT(x, want_x);
    CHECK_INT(w, want_w);
}

static void test_bar_extents(void)
{
    /* Full scale is 20 px each side of x = 30. */
    extent(&R,  1.0f, 1.0f, 30, 20);     /* +max: [30,50), the last pixel is 49 < 51 */
    extent(&R, -1.0f, 1.0f, 10, 20);     /* -max: [10,30) */
    extent(&R,  0.5f, 1.0f, 30, 10);     /* +max/2: 0.5 * 20 */
    extent(&R, -0.5f, 1.0f, 20, 10);     /* -max/2: [20,30) */
    extent(&R,  0.0f, 1.0f, 30, 0);
    extent(&R,  3.0f, 1.0f, 30, 20);     /* out of range clamps to full scale */
    extent(&R, -7.0f, 1.0f, 10, 20);
    extent(&R,  0.5f, 0.0f, 30, 0);      /* no scale, no fill */
    extent(&R,  2.5f, 5.0f, 30, 10);     /* the scale is vmax, not 1 */
}

static void tilt(float deg, int ex, int ey)
{
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    ui_gauge_tilt_points(&R, deg, &x0, &y0, &x1, &y1);
    CHECK_INT(x0, 30);                   /* 10 + 41 / 2 */
    CHECK_INT(y0, 40);                   /* 20 + 21 - 1 */
    CHECK_INT(x1, ex);
    CHECK_INT(y1, ey);
}

static void test_tilt_points(void)
{
    /* Length L = min(h - 1, w - 1 - w / 2) = min(20, 20) = 20. */
    tilt(0.0f,    30, 20);               /* straight up: 40 - 20 */
    tilt(15.0f,   35, 21);               /* 20 sin15 = 5.18 -> 5; 20 cos15 = 19.32 -> 19 */
    tilt(-15.0f,  25, 21);
    tilt(90.0f,   50, 40);               /* 20 sin90 = 20; 20 cos90 = 0 */
    tilt(-90.0f,  10, 40);
    tilt(200.0f,  50, 40);               /* clamped to +90 */
    tilt(-200.0f, 10, 40);
}

static bool inside(const ui_rect_t *r, int x, int y)
{
    return x >= r->x && x < r->x + r->w && y >= r->y && y < r->y + r->h;
}

static void test_geometry_inside_rect(void)
{
    static const ui_rect_t rects[] = {
        { 10, 20, 41, 21 }, { 5, 5, 40, 20 }, { 0, 0, 7, 3 }, { 30, 30, 60, 8 }, { 12, 9, 15, 40 },
    };
    static const float degs[] = { -400, -90, -45, -15, -1, 0, 1, 15, 33, 90, 400 };
    for (unsigned i = 0; i < sizeof rects / sizeof rects[0]; i++) {
        const ui_rect_t *r = &rects[i];
        for (unsigned d = 0; d < sizeof degs / sizeof degs[0]; d++) {
            int x0, y0, x1, y1;
            ui_gauge_tilt_points(r, degs[d], &x0, &y0, &x1, &y1);
            CHECK(inside(r, x0, y0));
            CHECK(inside(r, x1, y1));
            float v = degs[d] / 90.0f;
            int x, w;
            ui_gauge_bar_extent(r, v, 1.0f, &x, &w);
            CHECK(x >= r->x && x + w <= r->x + r->w);
        }
    }
}

static uint32_t hash_outside(const gfx_ctx_t *cv, const ui_rect_t *r)
{
    uint32_t h = 2166136261u;
    for (int y = 0; y < SH; y++)
        for (int x = 0; x < SW; x++) {
            if (inside(r, x, y)) continue;
            h ^= cv->buf[y * SW + x]; h *= 16777619u;
        }
    return h;
}

static void test_widgets_stay_inside(void)
{
    static const ui_rect_t rects[] = {
        { 10, 20, 41, 21 }, { 0, 0, 30, 10 }, { 60, 50, 40, 20 }, { 20, 30, 8, 8 },
    };
    for (unsigned i = 0; i < sizeof rects / sizeof rects[0]; i++) {
        const ui_rect_t *r = &rects[i];
        for (int widget = 0; widget < 3; widget++) {
            gfx_ctx_t *cv = gfx_canvas_new(SW, SH);
            ui_t *ui = ui_create(cv);
            CHECK(cv != NULL && ui != NULL);
            gfx_rect(cv, 0, 0, SW, SH, ui_theme(ui)->shadow ^ 0x0841);
            uint32_t before = hash_outside(cv, r);
            if (widget == 0)
                ui_value_row(ui, r, "Tilt very long label", "-123.456789", "deg/s");
            else if (widget == 1)
                ui_signed_bar(ui, r, -9.0f, 1.0f);
            else
                ui_tilt_indicator(ui, r, 90.0f);
            CHECK_INT(hash_outside(cv, r), before);
            int changed = 0;
            for (int y = r->y; y < r->y + r->h; y++)
                for (int x = r->x; x < r->x + r->w; x++)
                    if (cv->buf[y * SW + x] != (uint16_t)(ui_theme(ui)->shadow ^ 0x0841)) changed++;
            CHECK(changed > 0);
            ui_destroy(ui);
            gfx_canvas_free(cv);
        }
    }
}

static void test_bar_colours_follow_theme(void)
{
    gfx_ctx_t *cv = gfx_canvas_new(SW, SH);
    ui_t *ui = ui_create(cv);
    const ui_theme_t *t = ui_theme(ui);
    ui_signed_bar(ui, &R, 1.0f, 1.0f);
    CHECK_INT(cv->buf[25 * SW + 40], t->accent);     /* right of centre, filled */
    CHECK_INT(cv->buf[25 * SW + 15], t->panel_bg);   /* left of centre, empty */
    CHECK_INT(cv->buf[25 * SW + 30], t->border);     /* the centre tick */
    ui_destroy(ui);
    gfx_canvas_free(cv);
}

int main(void)
{
    test_bar_extents();
    test_tilt_points();
    test_geometry_inside_rect();
    test_widgets_stay_inside();
    test_bar_colours_follow_theme();
    return t_report("test_ui_gauge");
}
