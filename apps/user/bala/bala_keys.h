#pragma once

/*
 * The intent-to-action map, pure. The device glue (bala_ui.c) only carries the actions
 * out. BACK is the stop: with the motors enabled it disables them on every screen,
 * before anything else.
 */

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    BALA_SCREEN_MAIN = 0,
    BALA_SCREEN_MENU,
    BALA_SCREEN_CONFIRM_ENABLE,
    BALA_SCREEN_CONFIRM_WHEEL
} bala_screen_t;

typedef enum {
    BALA_ACT_NONE = 0,
    BALA_ACT_TRIM_DOWN,
    BALA_ACT_TRIM_UP,
    BALA_ACT_OPEN_MENU,
    BALA_ACT_MENU_PREV,
    BALA_ACT_MENU_NEXT,
    BALA_ACT_MENU_SELECT,
    BALA_ACT_MENU_CLOSE,
    BALA_ACT_CONFIRM,
    BALA_ACT_CANCEL,
    BALA_ACT_DISABLE_MOTORS,
    BALA_ACT_EXIT,
    BALA_ACT_CAPTURE         /* NEXT with the motors off: capture the balance point */
} bala_action_t;

/* `balancing`: the controller is ARMING or RUN. `intent` is an INPUT_INTENT_* value. */
bala_action_t bala_keys_map(bala_screen_t screen, bool balancing, bool motors_on, uint8_t intent);
