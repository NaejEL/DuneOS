#include "bala_trick.h"

#include <math.h>
#include <stddef.h>

#define PI_F 3.14159265f

static const bala_trick_def_t k_tricks[BALA_TRICK_COUNT] = {
    { BALA_TRICK_NONE,      "none",        0.0f,           0.0f },
    { BALA_TRICK_TURN_R90,  "Turn right 90",   0.5f * PI_F,    0.0f },
    { BALA_TRICK_TURN_L90,  "Turn left 90",   -0.5f * PI_F,    0.0f },
    { BALA_TRICK_TURN_R180, "Turn right 180",  PI_F,           0.0f },
    { BALA_TRICK_TURN_L180, "Turn left 180",  -PI_F,           0.0f },
    { BALA_TRICK_SPIN_R360, "Spin right 360",  2.0f * PI_F,    0.0f },
    { BALA_TRICK_STEP_FWD,  "Step forward",    0.0f,  BALA_TRICK_STEP_M },
    { BALA_TRICK_STEP_BACK, "Step back",       0.0f, -BALA_TRICK_STEP_M },
};

const bala_trick_def_t *bala_trick_def(bala_trick_id_t id)
{
    if ((int)id <= 0 || id >= BALA_TRICK_COUNT) return NULL;
    return &k_tricks[id];
}

bala_trick_reason_t bala_trick_check(bool running, float lean_rad, float speed_frac, bool busy,
                                     bala_trick_id_t id)
{
    if (!bala_trick_def(id)) return BALA_TRICK_UNKNOWN;
    if (!running) return BALA_TRICK_NOT_RUNNING;
    if (busy) return BALA_TRICK_BUSY;
    if (fabsf(lean_rad) >= BALA_TRICK_LEAN_MAX_DEG * PI_F / 180.0f) return BALA_TRICK_NOT_UPRIGHT;
    if (fabsf(speed_frac) >= BALA_TRICK_SPEED_FRAC) return BALA_TRICK_TOO_FAST;
    return BALA_TRICK_OK;
}

void bala_trick_init(bala_trick_t *t)
{
    t->id = BALA_TRICK_NONE;
    t->heading_target = t->p_target = t->rate_cmd = t->speed_cmd = 0.0f;
    t->turning = false;
}

void bala_trick_start(bala_trick_t *t, bala_trick_id_t id, float heading, float x)
{
    const bala_trick_def_t *d = bala_trick_def(id);
    bala_trick_init(t);
    if (!d) return;
    t->id = id;
    t->turning = d->yaw_rad != 0.0f;
    t->heading_target = heading + d->yaw_rad;
    t->p_target = x + d->dist_m;
}

void bala_trick_abort(bala_trick_t *t)
{
    bala_trick_init(t);
}

/* The speed that still stops inside `rem` at deceleration `acc`, capped at `vmax`. */
static float profile(float rem, float vmax, float acc)
{
    float v = sqrtf(2.0f * acc * fabsf(rem));
    if (v > vmax) v = vmax;
    return rem < 0.0f ? -v : v;
}

static float slew_to(float y, float target, float rate, float dt)
{
    float d = target - y, s = rate * dt;
    if (d > s) return y + s;
    if (d < -s) return y - s;
    return target;
}

bool bala_trick_step(bala_trick_t *t, float heading, float x, float dt,
                     float *rate_cmd, float *speed_cmd)
{
    *rate_cmd = 0.0f;
    *speed_cmd = 0.0f;
    if (t->id == BALA_TRICK_NONE) return false;

    if (t->turning) {
        float rem = t->heading_target - heading;
        if (fabsf(rem) < BALA_TRICK_YAW_DONE) {
            bala_trick_init(t);
            return false;
        }
        float want = profile(rem, BALA_TRICK_YAW_MAX, BALA_TRICK_YAW_ACC);
        t->rate_cmd = slew_to(t->rate_cmd, want, BALA_TRICK_YAW_ACC, dt);
        *rate_cmd = t->rate_cmd;
    } else {
        float rem = t->p_target - x;
        if (fabsf(rem) < BALA_TRICK_POS_DONE) {
            bala_trick_init(t);
            return false;
        }
        float want = profile(rem, BALA_TRICK_STEP_V, BALA_TRICK_STEP_ACC);
        t->speed_cmd = slew_to(t->speed_cmd, want, BALA_TRICK_STEP_ACC, dt);
        *speed_cmd = t->speed_cmd;
    }
    return true;
}
