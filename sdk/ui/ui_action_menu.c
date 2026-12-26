/*
 * ui_action_menu — action menu state machine. Pure: no gfx, no fd, no malloc,
 * so tests/host compiles it with the host CC. Rendering is ui_action_menu_draw.c.
 */

#include "duneos/ui_action_menu.h"
#include "duneos/ui_step.h"

void ui_action_menu_init(ui_action_menu_t *m, int x, int y, int w, int h,
                         const char *title, const ui_action_t *items, int count)
{
    if (!m) return;
    m->x = x; m->y = y; m->w = w; m->h = h;
    m->title = title;
    m->items = items;
    m->count = (items && count > 0) ? count : 0;
    m->sel   = 0;
}

static int move(ui_action_menu_t *m, int by)
{
    int to = ui_step(m->sel, by, m->count);
    if (to == m->sel) return UI_ACTION_MENU_NONE;
    m->sel = to;
    return UI_ACTION_MENU_MOVED;
}

int ui_action_menu_intent(ui_action_menu_t *m, const duneos_intent_t *it)
{
    if (!m || !it) return UI_ACTION_MENU_NONE;

    switch (it->kind) {
    case INPUT_INTENT_PREV:
    case INPUT_INTENT_ALT_PREV:
        return move(m, -1);
    case INPUT_INTENT_NEXT:
    case INPUT_INTENT_ALT_NEXT:
        return move(m, +1);
    case INPUT_INTENT_VALIDATE:
        if (m->count <= 0 || m->sel < 0 || m->sel >= m->count)
            return UI_ACTION_MENU_NONE;
        return m->items[m->sel].id;
    case INPUT_INTENT_BACK:
        return UI_ACTION_MENU_CANCEL;
    default:
        return UI_ACTION_MENU_NONE;
    }
}
