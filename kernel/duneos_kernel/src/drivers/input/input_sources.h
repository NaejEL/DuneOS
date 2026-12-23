#pragma once

#include <stdbool.h>
#include "duneos/screen_idle.h"

/*
 * What every input source shares: when to start, and the sleep-ready state
 * (INPUT-ISR-01, ADR 069).
 *
 * Sleep-ready is the state a source enters when the screen goes off and leaves
 * on the first input or when the screen comes back. In it a source holds no
 * power lock and every line that can carry an input is armed as a level wake
 * source. These calls come from one task (screen_power's), except start.
 */

/* Arms the sources that must wait for the safe-boot decision (the buttons share
 * a pin with the recovery pin). `safe_boot` keeps every source out of
 * sleep-ready for the rest of the boot. Idempotent. */
void input_sources_start(bool safe_boot);

bool input_sources_sleeping(void);

/* True when a wake line of a sleeping source is active: a key held down, a knob
 * turned. The recovery path when the edge or the wake failed. */
bool input_sources_wake_active(void);

/* Applies the screen policy's transition; `line_active` is the result of
 * input_sources_wake_active() that produced it. */
void input_sources_step(screen_idle_transition_t transition, bool line_active);
