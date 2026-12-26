#pragma once

/*
 * What the main screen says, in plain words, pure: one headline and one instruction for the state
 * the robot is in, and the reason the capture of the balance point gave when it refused. The
 * strings are at most BALA_SCREEN_CHARS long.
 */

#include <stdbool.h>
#include <stddef.h>

#include "bala_ctrl.h"

#define BALA_SCREEN_CHARS 36

typedef struct {
    bala_mode_t mode;
    bool motors_on;
    bool base_ok, imu_ok;
    bool no_sd;                   /* no card was found: the run is not recorded (a failed write is not this) */
    bool rec_failed;              /* the card is there but the recording stopped on an error (klog has the step) */
} bala_screen_in_t;

typedef struct {
    const char *headline;
    const char *instruction;
    const char *note;             /* a second line, NULL when there is none */
} bala_screen_text_t;

bala_screen_text_t bala_screen_text(const bala_screen_in_t *in);

/* The status line for a finished capture, NULL while it runs or when none was asked. */
const char *bala_screen_capture(bala_cap_t cap);
