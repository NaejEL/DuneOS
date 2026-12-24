#pragma once

#include <stdbool.h>

#include "duneos/ui_action_menu.h"

/* Feeds one intent to a Settings action menu. *redraw is set when the highlight
 * moved: the screen no longer shows the menu's state. A chosen item or a cancel
 * is the caller's to act on, and it redraws as part of that. */
int sm_menu_feed(ui_action_menu_t *m, const duneos_intent_t *it, bool *redraw);
