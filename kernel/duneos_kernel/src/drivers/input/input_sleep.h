#pragma once

#include <stdbool.h>
#include "duneos/screen_idle.h"

/*
 * The sleep-ready decision of the input sources (INPUT-ISR-01, ADR 069).
 *
 * Pure: no ESP-IDF, no FreeRTOS, no lock. The caller serialises every call.
 * Sleep-ready is entered when the screen goes off and left on the first input
 * or when the screen comes back; a safe boot never enters it, so the board
 * keeps every source awake while it is being rescued.
 */

typedef struct {
    bool ready;
    bool safe_boot;
} input_sleep_t;

typedef enum {
    INPUT_SLEEP_STAY = 0,
    INPUT_SLEEP_ENTER,
    INPUT_SLEEP_LEAVE,
} input_sleep_action_t;

void input_sleep_init(input_sleep_t *s, bool safe_boot);

/* `transition` is what the screen policy just decided; `input_seen` is a wake
 * line found active (the held-key backstop) or an event delivered. */
input_sleep_action_t input_sleep_step(input_sleep_t *s,
                                      screen_idle_transition_t transition,
                                      bool input_seen);
