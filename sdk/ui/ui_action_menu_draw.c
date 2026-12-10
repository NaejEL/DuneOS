/*
 * ui_action_menu_draw — rendering for the action menu. Split from
 * ui_action_menu.c so the state machine stays free of libgfx and compiles on
 * the host.
 */

#include "duneos/ui.h"
#include "duneos/ui_action_menu.h"

#define ROW_H  UI_ACTION_MENU_ROW_H

void ui_action_menu_draw(ui_t *ui, const ui_action_menu_t *m)
{
    if (!ui || !m || m->w < 8 || m->h < ROW_H) return;

    const ui_theme_t *th = ui_theme(ui);
    int pad = th->pad;

    ui_panel(ui, m->x, m->y, m->w, m->h, true);

    int y = m->y + pad;
    if (m->title) {
        ui_label(ui, m->x + pad, y + (ROW_H - 8) / 2, m->w - 2 * pad, m->title,
                 UI_ALIGN_LEFT, th->accent, th->panel_bg);
        y += ROW_H;
    }

    int bottom = m->y + m->h - pad;
    for (int i = 0; i < m->count && y + ROW_H <= bottom; i++, y += ROW_H) {
        bool on = (i == m->sel);
        uint16_t bg = on ? th->accent    : th->panel_bg;
        uint16_t fg = on ? th->accent_fg : th->fg;
        gfx_rect(ui_gfx(ui), m->x + 1, y, m->w - 2, ROW_H, bg);
        ui_label(ui, m->x + pad + 2, y + (ROW_H - 8) / 2, m->w - 2 * pad - 2,
                 m->items[i].label ? m->items[i].label : "", UI_ALIGN_LEFT,
                 fg, bg);
    }
}
