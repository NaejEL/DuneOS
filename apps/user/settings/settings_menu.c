#include "settings_menu.h"

int sm_menu_feed(ui_action_menu_t *m, const duneos_intent_t *it, bool *redraw)
{
    int r = ui_action_menu_intent(m, it);
    *redraw = (r == UI_ACTION_MENU_MOVED);
    return r;
}
