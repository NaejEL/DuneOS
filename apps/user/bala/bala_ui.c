#include "bala_ui.h"

#include "bala_screen.h"

#include <stdio.h>
#include <string.h>

#define MIN_REPAINT_MS 200
#define ROW_PAD        3

enum { F_MODE, F_MOTORS, F_TILT, F_TRIM, F_HEADING, F_OUT_L, F_OUT_R, F_COUNTERS, F_STATUS, F_REMOTE, F_HELP, F_NOTE };

static void fx1(char *b, size_t n, float v)
{
    int c = (int)(v * 10.0f + (v >= 0.0f ? 0.5f : -0.5f));
    int a = c < 0 ? -c : c;
    snprintf(b, n, "%s%d.%d", c < 0 ? "-" : "", a / 10, a % 10);
}

int bala_ui_open(bala_ui_t *u)
{
    memset(u, 0, sizeof(*u));
    u->remote_text = "";
    u->gfx = gfx_open_mode(GFX_MODE_STREAM);
    if (!u->gfx) return -1;
    u->ui = ui_create(u->gfx);
    if (!u->ui) { gfx_close(u->gfx); u->gfx = NULL; return -1; }
    ui_size(u->ui, &u->w, &u->h);
    u->bar_h = 8 + 2 * ui_theme(u->ui)->pad;
    u->shown_tilt = u->shown_out_l = u->shown_out_r = 1000000;
    return 0;
}

void bala_ui_close(bala_ui_t *u)
{
    if (u->ui) ui_destroy(u->ui);
    if (u->gfx) gfx_close(u->gfx);
    u->ui = NULL;
    u->gfx = NULL;
}

static ui_rect_t row_rect(const bala_ui_t *u, int index)
{
    int pad = ui_theme(u->ui)->pad;
    int rh = 8 + ROW_PAD;
    int x0 = pad + 78;
    ui_rect_t r = { x0, u->bar_h + pad + index * rh, (int)u->w - x0 - pad, rh };
    return r;
}

static ui_rect_t tilt_rect(const bala_ui_t *u)
{
    int pad = ui_theme(u->ui)->pad;
    ui_rect_t r = { pad, u->bar_h + pad, 72, 72 };
    return r;
}

static ui_rect_t bar_rect(const bala_ui_t *u, int index)
{
    int pad = ui_theme(u->ui)->pad;
    ui_rect_t r = { pad, u->bar_h + pad + 84 + index * 22, (int)u->w - 2 * pad, 16 };
    return r;
}

static ui_rect_t line_rect(const bala_ui_t *u, int index)
{
    int pad = ui_theme(u->ui)->pad;
    ui_rect_t r = { pad, u->bar_h + pad + 132 + index * (8 + ROW_PAD), (int)u->w - 2 * pad, 8 + ROW_PAD };
    return r;
}

static bool changed(bala_ui_t *u, int field, const char *text, bool force)
{
    if (!force && strcmp(u->shown[field], text) == 0) return false;
    snprintf(u->shown[field], sizeof(u->shown[field]), "%s", text);
    return true;
}

static void paint_row(bala_ui_t *u, int field, int row, const char *label, const char *value,
                      const char *unit, bool force)
{
    if (!changed(u, field, value, force)) return;
    ui_rect_t r = row_rect(u, row);
    ui_value_row(u->ui, &r, label, value, unit);
    ui_flush_rect(u->ui, &r);
}

static void paint_line(bala_ui_t *u, int field, int line, const char *label, const char *text, bool force)
{
    if (!changed(u, field, text, force)) return;
    ui_rect_t r = line_rect(u, line);
    ui_value_row(u->ui, &r, label, text, NULL);
    ui_flush_rect(u->ui, &r);
}

void bala_ui_main(bala_ui_t *u, const bala_run_snap_t *s, uint32_t now_ms, bool force)
{
    if (!force && (uint32_t)(now_ms - u->last_ms) < MIN_REPAINT_MS) return;
    u->last_ms = now_ms;
    if (force) {
        ui_clear(u->ui);
        ui_statusbar_top(u->ui, "Bala");
        ui_statusbar(u->ui, "BACK stop  OK menu  +/- trim");
        memset(u->shown, 0, sizeof(u->shown));
        u->shown_tilt = u->shown_out_l = u->shown_out_r = 1000000;
        ui_flush(u->ui);
    }

    char b[28];
    bala_screen_in_t si = { s->s.mode, s->s.motors_on, s->base_ok, s->imu_ok, u->no_sd };
    bala_screen_text_t tx = bala_screen_text(&si);
    paint_row(u, F_MODE, 0, "state", tx.headline, NULL, force);
    paint_row(u, F_MOTORS, 1, "motors", s->s.motors_on ? "ON" : "off", NULL, force);

    fx1(b, sizeof(b), s->s.tilt_deg);
    paint_row(u, F_TILT, 2, "tilt", b, "deg", force);
    fx1(b, sizeof(b), s->s.trim_deg);
    paint_row(u, F_TRIM, 3, "trim", b, "deg", force);
    fx1(b, sizeof(b), s->s.heading_deg);
    paint_row(u, F_HEADING, 4, "heading", b, "deg", force);

    int tilt_i = (int)(s->s.tilt_deg + (s->s.tilt_deg >= 0.0f ? 0.5f : -0.5f));
    if (force || tilt_i != u->shown_tilt) {
        u->shown_tilt = tilt_i;
        ui_rect_t r = tilt_rect(u);
        ui_panel(u->ui, r.x, r.y, r.w, r.h, true);
        ui_tilt_indicator(u->ui, &r, s->s.tilt_deg);
        ui_flush_rect(u->ui, &r);
    }

    int ol = (int)(s->s.out_l * 20.0f), orr = (int)(s->s.out_r * 20.0f);
    if (force || ol != u->shown_out_l) {
        u->shown_out_l = ol;
        ui_rect_t r = bar_rect(u, 0);
        ui_panel(u->ui, r.x, r.y, r.w, r.h, true);
        ui_signed_bar(u->ui, &r, s->s.out_l, 1.0f);
        ui_flush_rect(u->ui, &r);
    }
    if (force || orr != u->shown_out_r) {
        u->shown_out_r = orr;
        ui_rect_t r = bar_rect(u, 1);
        ui_panel(u->ui, r.x, r.y, r.w, r.h, true);
        ui_signed_bar(u->ui, &r, s->s.out_r, 1.0f);
        ui_flush_rect(u->ui, &r);
    }

    char cnt[28];
    snprintf(cnt, sizeof(cnt), "%u/%u", (unsigned)s->s.overruns, (unsigned)s->s.i2c_err);
    paint_line(u, F_COUNTERS, 0, "overruns/i2c err", cnt, force);
    paint_line(u, F_STATUS, 1, "", u->status ? u->status : "", force);
    paint_line(u, F_REMOTE, 2, "", u->remote_text, force);
    paint_line(u, F_HELP, 3, "", tx.instruction, force);
    paint_line(u, F_NOTE, 4, "", tx.note ? tx.note : "", force);
}

void bala_ui_remote(bala_ui_t *u, const char *text, bool on)
{
    u->remote_text = text;
    u->remote_on = on;
}

void bala_ui_status(bala_ui_t *u, const char *text)
{
    u->status = text;
}

void bala_ui_menu_open(bala_ui_t *u, const bala_run_snap_t *s)
{
    snprintf(u->enable_label, sizeof(u->enable_label), "%s", s->s.motors_on ? "Disable motors" : "Enable motors");
    snprintf(u->learn_label, sizeof(u->learn_label), "Learn trim: %s", s->learn_trim ? "on" : "off");
    static const char *const fixed[BALA_M_COUNT] = {
        NULL, "Trim +0.1", "Trim -0.1", NULL, "Save settings", "Turn right 90", "Turn left 90",
        "Turn right 180", "Turn left 180", "Spin 360", "Step forward", "Step back", "Wheel test", NULL,
        "Exit",
    };
    for (int i = 0; i < BALA_M_COUNT; i++) {
        u->items[i].id = i;
        u->items[i].label = fixed[i];
    }
    u->items[BALA_M_ENABLE].label = u->enable_label;
    u->items[BALA_M_LEARN].label = u->learn_label;
    snprintf(u->remote_label, sizeof(u->remote_label), "Remote: %s", u->remote_on ? "on" : "off");
    u->items[BALA_M_REMOTE].label = u->remote_label;
    int pad = ui_theme(u->ui)->pad;
    int mh = (BALA_M_COUNT + 1) * UI_ACTION_MENU_ROW_H + 2 * pad;
    if (mh > (int)u->h - u->bar_h) mh = (int)u->h - u->bar_h;
    ui_action_menu_init(&u->menu, pad, u->bar_h, (int)u->w - 2 * pad, mh, "Bala", u->items, BALA_M_COUNT);
}

void bala_ui_menu_draw(bala_ui_t *u)
{
    ui_clear(u->ui);
    ui_action_menu_draw(u->ui, &u->menu);
    ui_flush(u->ui);
}

void bala_ui_confirm(bala_ui_t *u, bala_confirm_t which)
{
    if (which == BALA_CONFIRM_ENABLE)
        ui_message(u->ui, "Enable motors?", "The wheels will drive.\nHold the robot upright.\nOK confirms, BACK cancels");
    else
        ui_message(u->ui, "Wheel test", "The wheels will spin.\nKeep them in the air.\nOK confirms, BACK cancels");
    ui_flush(u->ui);
}

const char *bala_ui_trick_reason(bala_trick_reason_t r)
{
    switch (r) {
    case BALA_TRICK_OK:          return NULL;
    case BALA_TRICK_NOT_RUNNING: return "trick: not balancing";
    case BALA_TRICK_NOT_UPRIGHT: return "trick: not upright";
    case BALA_TRICK_TOO_FAST:    return "trick: too fast";
    case BALA_TRICK_BUSY:        return "trick: busy";
    default:                     return "trick: refused";
    }
}
