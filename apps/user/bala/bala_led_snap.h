#pragma once

/* The pure unit's input from a control-thread snapshot; the caller fills the rest. */

#include "bala_led.h"
#include "bala_run.h"

static inline void bala_led_in_from_snap(bala_led_in_t *in, const bala_run_snap_t *s)
{
    in->mode = s->s.mode;
    in->fault = s->s.fault;
    in->failed = s->failed;
    in->gains_failed = s->gains_failed;
    in->wheel_busy = s->wheel_busy;
    in->motors_on = s->s.motors_on;
    in->lean_deg = s->s.tilt_deg;
    in->trim_deg = s->s.trim_deg;
    in->ref_speed = s->ref_speed;
    in->ref_turn = s->ref_turn;
    in->arm_frac = s->arm_frac;
}
