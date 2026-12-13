#pragma once

#include "duneos/input_ioctl.h"

/*
 * Internal API shared between drv_input.c (infrastructure) and hardware
 * backends (kb_iomatrix.c, future btn_gpio.c, enc_quadrature.c …).
 *
 * Backends call drv_input_push_event() to post events into the ring buffer.
 * Safe to call from any FreeRTOS task context (not from ISR).
 */
void drv_input_push_event(const input_event_t *ev);

/* The ring lock, for state that must stay consistent with the ring from both
 * ISR and task context (screen idle policy, PWR-01). Task context only. */
void drv_input_state_lock(void);
void drv_input_state_unlock(void);
