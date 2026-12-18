#include "input_sleep.h"

void input_sleep_init(input_sleep_t *s, bool safe_boot)
{
    s->ready     = false;
    s->safe_boot = safe_boot;
}

input_sleep_action_t input_sleep_step(input_sleep_t *s,
                                      screen_idle_transition_t transition,
                                      bool input_seen)
{
    if (!s->ready) {
        if (transition != SCREEN_IDLE_TO_OFF || s->safe_boot)
            return INPUT_SLEEP_STAY;
        s->ready = true;
        return INPUT_SLEEP_ENTER;
    }
    if (input_seen || transition == SCREEN_IDLE_TO_ON) {
        s->ready = false;
        return INPUT_SLEEP_LEAVE;
    }
    return INPUT_SLEEP_STAY;
}
