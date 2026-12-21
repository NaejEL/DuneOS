#pragma once

/*
 * libui gauges — a value row, a centred signed bar and a tilt indicator, for a live
 * readout that repaints one small rectangle instead of the screen. Each draws only
 * inside the rectangle it is given, in the colours of ui_theme(), in scale-1 text.
 * Link $SDK/ui/ui_gauge.c (with ui.c).
 *
 * The placement is pure and exposed so it can be tested without a screen: a
 * geometry function takes a rectangle and numbers and returns pixels that always
 * lie inside the rectangle.
 *
 *   ui_rect_t r = { 0, 40, 160, 10 };
 *   ui_signed_bar(ui, &r, out_left, 1.0f);     // -1..+1, centred
 *   ui_flush_rect(ui, &r);
 */

#include "duneos/ui.h"

/* "<label> ........ <value> <unit>": label on the left, value and unit on the right.
 * The rectangle is cleared first. unit may be NULL. */
void ui_value_row(ui_t *ui, const ui_rect_t *r, const char *label, const char *value,
                  const char *unit);

/* A bar growing from the middle of r: to the right for v > 0, to the left for
 * v < 0, full half-width at |v| = vmax. |v| above vmax is clamped. */
void ui_signed_bar(ui_t *ui, const ui_rect_t *r, float v, float vmax);

/* A line from the bottom centre of r, tilted by `deg` (positive to the right,
 * clamped to +-90), as long as the rectangle allows. */
void ui_tilt_indicator(ui_t *ui, const ui_rect_t *r, float deg);

/* ----- pure geometry ------------------------------------------------------- */

/* The filled part of a signed bar: x and width, within [r->x, r->x + r->w).
 * Half the width is the full scale; the fill starts at x + w / 2. vmax <= 0 or
 * v == 0 gives a width of 0. */
void ui_gauge_bar_extent(const ui_rect_t *r, float v, float vmax, int *x, int *w);

/* The two end points of the tilt line, both inside r: the base at the bottom
 * centre, the tip at the rounded length L = min(h - 1, w - 1 - w / 2) along deg
 * from vertical. */
void ui_gauge_tilt_points(const ui_rect_t *r, float deg, int *x0, int *y0, int *x1, int *y1);
