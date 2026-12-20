#pragma once

/*
 * Tricks: a turn closed on the integrated heading, or a step closed on the ground
 * position. A table keyed by id; the controller asks before it starts one and
 * aborts it on a manual command, a fall, a fault, disabled motors or a stale source.
 */

#include <stdbool.h>

typedef enum {
    BALA_TRICK_NONE = 0,
    BALA_TRICK_TURN_R90,
    BALA_TRICK_TURN_L90,
    BALA_TRICK_TURN_R180,
    BALA_TRICK_TURN_L180,
    BALA_TRICK_SPIN_R360,
    BALA_TRICK_STEP_FWD,
    BALA_TRICK_STEP_BACK,
    BALA_TRICK_COUNT
} bala_trick_id_t;

typedef enum {
    BALA_TRICK_OK = 0,
    BALA_TRICK_NOT_RUNNING,   /* not in RUN */
    BALA_TRICK_NOT_UPRIGHT,   /* |lean| over 5 deg */
    BALA_TRICK_TOO_FAST,      /* |speed| over 20 % of the commanded maximum */
    BALA_TRICK_BUSY,          /* one is already running */
    BALA_TRICK_UNKNOWN
} bala_trick_reason_t;

typedef struct {
    bala_trick_id_t id;
    const char     *name;
    float           yaw_rad;   /* signed, positive turns right; 0 for a step */
    float           dist_m;    /* signed, positive forward; 0 for a turn */
} bala_trick_def_t;

#define BALA_TRICK_STEP_M       0.15f    /* the distance of a step, m */
#define BALA_TRICK_YAW_MAX      2.0f     /* rad/s, the cruise rate of a turn */
#define BALA_TRICK_YAW_ACC      6.0f     /* rad/s^2, trapezoid ramps */
#define BALA_TRICK_STEP_V       0.25f    /* m/s, cruise speed of a step */
#define BALA_TRICK_STEP_ACC     0.8f     /* m/s^2 */
#define BALA_TRICK_YAW_DONE     0.035f   /* rad left when a turn ends (2 deg) */
#define BALA_TRICK_POS_DONE     0.01f    /* m left when a step ends */
#define BALA_TRICK_LEAN_MAX_DEG 5.0f
#define BALA_TRICK_SPEED_FRAC   0.2f

const bala_trick_def_t *bala_trick_def(bala_trick_id_t id);

bala_trick_reason_t bala_trick_check(bool running, float lean_rad, float speed_frac, bool busy,
                                     bala_trick_id_t id);

typedef struct {
    bala_trick_id_t id;      /* NONE when idle */
    float heading_target;    /* rad */
    float p_target;          /* m */
    float rate_cmd;          /* rad/s, the trapezoid's current rate */
    float speed_cmd;         /* m/s */
    bool  turning;
} bala_trick_t;

void bala_trick_init(bala_trick_t *t);
void bala_trick_start(bala_trick_t *t, bala_trick_id_t id, float heading, float x);
void bala_trick_abort(bala_trick_t *t);

/* One control period. Returns true while the trick runs; *rate_cmd (rad/s, positive
 * right) and *speed_cmd (m/s) are what to follow. On the step that finishes it
 * returns false with both at 0. */
bool bala_trick_step(bala_trick_t *t, float heading, float x, float dt,
                     float *rate_cmd, float *speed_cmd);
