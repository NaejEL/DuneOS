#include "bala_keys.h"

#include "duneos/input_ioctl.h"

bala_action_t bala_keys_map(bala_screen_t screen, bool balancing, bool motors_on, uint8_t intent)
{
    if (intent == INPUT_INTENT_BACK) {
        if (motors_on) return BALA_ACT_DISABLE_MOTORS;
        return screen == BALA_SCREEN_MAIN ? BALA_ACT_EXIT
               : screen == BALA_SCREEN_MENU ? BALA_ACT_MENU_CLOSE : BALA_ACT_CANCEL;
    }
    switch (screen) {
    case BALA_SCREEN_MAIN:
        if (intent == INPUT_INTENT_PREV) return balancing ? BALA_ACT_TRIM_DOWN : BALA_ACT_NONE;
        if (intent == INPUT_INTENT_NEXT) return balancing ? BALA_ACT_TRIM_UP : motors_on ? BALA_ACT_NONE : BALA_ACT_CAPTURE;
        if (intent == INPUT_INTENT_VALIDATE || intent == INPUT_INTENT_MENU) return BALA_ACT_OPEN_MENU;
        return BALA_ACT_NONE;
    case BALA_SCREEN_MENU:
        if (intent == INPUT_INTENT_PREV) return BALA_ACT_MENU_PREV;
        if (intent == INPUT_INTENT_NEXT) return BALA_ACT_MENU_NEXT;
        if (intent == INPUT_INTENT_VALIDATE) return BALA_ACT_MENU_SELECT;
        if (intent == INPUT_INTENT_MENU) return BALA_ACT_MENU_CLOSE;
        return BALA_ACT_NONE;
    case BALA_SCREEN_CONFIRM_ENABLE:
    case BALA_SCREEN_CONFIRM_WHEEL:
        return intent == INPUT_INTENT_VALIDATE ? BALA_ACT_CONFIRM : BALA_ACT_NONE;
    }
    return BALA_ACT_NONE;
}
