#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "duneos/input_ioctl.h"

/*
 * Screen inactivity policy (PWR-01, ADR 051).
 *
 * Pure: no ESP-IDF, no FreeRTOS, no lock. The caller serialises every call and
 * supplies the clock in milliseconds; all arithmetic is modulo 2^32.
 */

#define SCREEN_IDLE_WAKE_GRACE_MS  300u
#define SCREEN_IDLE_MAX_TIMEOUT_S  86400u

typedef enum {
    SCREEN_IDLE_ON  = 0,
    SCREEN_IDLE_OFF = 1,
} screen_idle_state_t;

typedef enum {
    SCREEN_IDLE_NO_CHANGE = 0,
    SCREEN_IDLE_TO_OFF,
    SCREEN_IDLE_TO_ON,
} screen_idle_transition_t;

typedef struct {
    screen_idle_state_t state;
    uint32_t timeout_s;
    uint32_t last_ms;
    uint32_t wake_ms;
    uint16_t swallow_code;
    bool     wake_grace;
    bool     swallow_key;
    bool     display_locked;
} screen_idle_t;

void screen_idle_init(screen_idle_t *s, uint32_t timeout_s, uint32_t now_ms);

/* Restarts the countdown from now_ms; leaves ON/OFF untouched. */
void screen_idle_set_timeout(screen_idle_t *s, uint32_t timeout_s, uint32_t now_ms);

/* Decides one input event. *deliver is false when the event must not reach the
 * ring. Returns SCREEN_IDLE_TO_ON when this event woke the screen. The event's
 * own time_ms is the clock. */
screen_idle_transition_t screen_idle_event(screen_idle_t *s, const input_event_t *ev,
                                           bool *deliver);

/* The display wake lock (ADR 067). Held: screen_idle_tick() never turns the screen
 * off; input is decided exactly as before. Releasing the last holder restarts the
 * countdown from now_ms, so the screen goes dark one timeout later. Taking the lock
 * while the screen is off does not light it: an app is not activity. */
void screen_idle_set_display_lock(screen_idle_t *s, bool held, uint32_t now_ms);

screen_idle_transition_t screen_idle_tick(screen_idle_t *s, uint32_t now_ms);
