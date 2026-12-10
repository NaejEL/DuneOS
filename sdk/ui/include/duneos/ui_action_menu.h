#pragma once

/*
 * libui — action menu: a short list of verbs an app offers on INPUT_INTENT_MENU.
 *
 * How a board with no keyboard reaches what a keyboard does with a letter
 * shortcut: the app opens this on MENU (a long press on the T-Embed's knob) and
 * the user picks the action with PREV/NEXT/VALIDATE. A keyboard board never
 * yields MENU, so its letter shortcuts are untouched.
 *
 * Caller-owned state and caller-owned item array, no malloc, no writable
 * statics — so a captured app can use it. Two TUs:
 *   ui_action_menu.c       the state machine — pure, host-compiled and tested
 *   ui_action_menu_draw.c  the rendering, which needs libgfx
 * Nothing else in sdk/ui references either; an app that does not list them in
 * its manifest pays zero bytes.
 *
 * Usage:
 *   ui_action_t acts[3]; int n = 0;
 *   acts[n++] = (ui_action_t){ ACT_RESCAN, "Rescan" };
 *   ui_action_menu_t m;
 *   ui_action_menu_init(&m, x, y, w, h, "Actions", acts, n);
 *   ui_action_menu_draw(ui, &m);
 *   ... int r = ui_action_menu_intent(&m, &it);
 *       r >= 0 is the chosen id; UI_ACTION_MENU_CANCEL closes it ...
 */

#include <stdint.h>
#include <stdbool.h>

#include "duneos/input_ioctl.h"

#ifndef UI_T_DECLARED
#define UI_T_DECLARED
typedef struct ui ui_t;
#endif

/* Non-negative results are item ids, so the outcomes are all negative. */
#define UI_ACTION_MENU_NONE    (-1)   /* intent ignored, nothing changed      */
#define UI_ACTION_MENU_MOVED   (-2)   /* selection changed — redraw           */
#define UI_ACTION_MENU_CANCEL  (-3)   /* BACK — close the menu, do nothing    */

typedef struct {
    int         id;      /* returned on VALIDATE; must be >= 0 */
    const char *label;
} ui_action_t;

typedef struct {
    int                x, y, w, h;
    const char        *title;   /* may be NULL */
    const ui_action_t *items;   /* borrowed, caller storage */
    int                count;
    int                sel;
} ui_action_menu_t;

void ui_action_menu_init(ui_action_menu_t *m, int x, int y, int w, int h,
                         const char *title, const ui_action_t *items, int count);

/*
 * Feed one intent.
 *   PREV / ALT_PREV, NEXT / ALT_NEXT   move by one item, clamped at both ends
 *   VALIDATE                           returns items[sel].id
 *   BACK                               UI_ACTION_MENU_CANCEL
 *   anything else (TEXT, ERASE, MENU)  UI_ACTION_MENU_NONE
 * Clamped rather than wrapping: the list is a handful of verbs, and a wheel
 * flick overshooting onto the first one again would pick the wrong action.
 */
int ui_action_menu_intent(ui_action_menu_t *m, const duneos_intent_t *it);

/* ui_action_menu_draw.c. The title (when set) and each item take one row of
 * UI_ACTION_MENU_ROW_H px inside the theme padding; size `h` to fit them, as
 * rows that do not fit are not drawn. */
#define UI_ACTION_MENU_ROW_H  12
void ui_action_menu_draw(ui_t *ui, const ui_action_menu_t *m);
