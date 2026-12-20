#include "duneos/ui_gauge.h"

#include <math.h>
#include <string.h>

static int round_i(float v)
{
    return (int)(v < 0.0f ? v - 0.5f : v + 0.5f);
}

void ui_gauge_bar_extent(const ui_rect_t *r, float v, float vmax, int *x, int *w)
{
    int half = r->w / 2;
    int cx = r->x + half;
    int n = 0;
    if (vmax > 0.0f) {
        float a = fabsf(v) / vmax;
        if (a > 1.0f) a = 1.0f;
        n = round_i(a * (float)half);
    }
    *w = n;
    *x = (v < 0.0f) ? cx - n : cx;
}

void ui_gauge_tilt_points(const ui_rect_t *r, float deg, int *x0, int *y0, int *x1, int *y1)
{
    if (deg > 90.0f) deg = 90.0f;
    if (deg < -90.0f) deg = -90.0f;
    int len = r->h - 1;
    int side = r->w - 1 - r->w / 2;
    if (side < len) len = side;
    float rad = deg * 3.14159265f / 180.0f;
    *x0 = r->x + r->w / 2;
    *y0 = r->y + r->h - 1;
    *x1 = *x0 + round_i((float)len * sinf(rad));
    *y1 = *y0 - round_i((float)len * cosf(rad));
}

void ui_value_row(ui_t *ui, const ui_rect_t *r, const char *label, const char *value,
                  const char *unit)
{
    if (!ui || !r) return;
    const ui_theme_t *t = ui_theme(ui);
    gfx_rect(ui_gfx(ui), r->x, r->y, r->w, r->h, t->bg);

    char buf[40];
    size_t n = 0;
    if (value) {
        n = strlen(value);
        if (n > sizeof(buf) - 1) n = sizeof(buf) - 1;
        memcpy(buf, value, n);
    }
    if (unit && n + 2 < sizeof(buf)) {
        buf[n++] = ' ';
        size_t u = strlen(unit);
        if (u > sizeof(buf) - 1 - n) u = sizeof(buf) - 1 - n;
        memcpy(buf + n, unit, u);
        n += u;
    }
    buf[n] = '\0';

    int rw = (int)n * GFX_FONT_W;
    if (rw > r->w) rw = r->w;
    if (label) ui_label(ui, r->x, r->y, r->w - rw, label, UI_ALIGN_LEFT, t->fg, t->bg);
    if (rw > 0) ui_label(ui, r->x + r->w - rw, r->y, rw, buf, UI_ALIGN_RIGHT, t->fg, t->bg);
}

void ui_signed_bar(ui_t *ui, const ui_rect_t *r, float v, float vmax)
{
    if (!ui || !r) return;
    const ui_theme_t *t = ui_theme(ui);
    gfx_ctx_t *g = ui_gfx(ui);
    gfx_rect(g, r->x, r->y, r->w, r->h, t->panel_bg);
    int x, w;
    ui_gauge_bar_extent(r, v, vmax, &x, &w);
    if (w > 0) gfx_rect(g, x, r->y, w, r->h, t->accent);
    gfx_rect(g, r->x + r->w / 2, r->y, 1, r->h, t->border);
}

void ui_tilt_indicator(ui_t *ui, const ui_rect_t *r, float deg)
{
    if (!ui || !r) return;
    const ui_theme_t *t = ui_theme(ui);
    gfx_ctx_t *g = ui_gfx(ui);
    gfx_rect(g, r->x, r->y, r->w, r->h, t->panel_bg);
    int x0, y0, x1, y1;
    ui_gauge_tilt_points(r, 0.0f, &x0, &y0, &x1, &y1);
    gfx_rect(g, x1, y1, 1, y0 - y1 + 1, t->border);
    ui_gauge_tilt_points(r, deg, &x0, &y0, &x1, &y1);

    int dx = x1 > x0 ? x1 - x0 : x0 - x1, sx = x0 < x1 ? 1 : -1;
    int dy = y1 > y0 ? y0 - y1 : y1 - y0, sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        gfx_pixel(g, x0, y0, t->accent);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}
