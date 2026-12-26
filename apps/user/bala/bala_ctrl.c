#include <errno.h>
#include "bala_ctrl.h"

#include <math.h>
#include <string.h>

#include "bala_gains.h"

#define YAW_KP        0.03f
#define YAW_KI        0.15f
#define V_ACCEL       0.8f      /* m/s^2, the slew of the speed reference */
#define W_ACCEL       8.0f      /* rad/s^2, the slew of the turn-rate reference */
#define TRIM_KP_RAD   0.0698f   /* rad/s of learned trim per metre of drift: 0.2 deg/s at 5 cm */
#define SPEED_EPS     1e-3f
/* The dead-zone lift is a steep, high-gain step around zero; unfiltered it makes the light, strong
 * corners of the plant chatter from one period to the next. A short lag on the lift alone, not on
 * the balance command, removes that without adding phase to the path that balances. */
#define LIFT_TAU_S    0.0195f
/* The over-lift fades to the modelled dead zone (times DZ_FAR_FACTOR) by |u| = DZ_KNEE: a large
 * command, which the drive follows whatever its dead zone, is not pushed by it. */
#define DZ_KNEE       0.306f
#define DZ_FAR_FACTOR 0.925f
/* A speed command is held to this share of the top speed the drive reaches (0.28 m/s: 43 mm wheels at 13.1 rad/s): the simulated robot
 * stands a full speed command of 0.15 m/s and falls at 0.19, and a v_cmd_max of 0.4 saved by an earlier build would otherwise ask for more. */
#define V_CMD_VMAX_SHARE 0.5f

/* With no speed asked, the place the robot holds is never further away than a leash. Moving faster than LEASH_FAST it is
 * being pushed: a short leash, so that it settles where it is let go. Still, or creeping on a slope, a long one: the pull
 * holds it there while the trim learns. */
#define LEASH_LONG_M   0.11f
#define LEASH_SHORT_M  0.05f
#define LEASH_SLOW     0.02f    /* m/s */
#define LEASH_FAST     0.05f
#define LEASH_TAU_S    0.3f
/* Wheels at the speed ceiling while the lean stays within HOT_LEAN: lifted, cut after hot_s. Saturated in any other way:
 * pushed or held, HOT_PUSHED times as long. */
#define HOT_LEAN     (3.0f * BALA_DEG)
#define HOT_PUSHED   4.0f
/* With no fresh sample the last command is held this long, then faded to zero by GAP_ZERO_S. */
#define GAP_HOLD_S   0.02f
#define GAP_ZERO_S   0.06f
/* Past this the lean starts again from the accelerometer instead of the gyro. */
#define GAP_LOST_S   0.2f

bala_ctrl_cfg_t bala_ctrl_cfg_default(void)
{
    static const bala_ctrl_cfg_t k = {
        .period = 1.0f / (float)BALA_K_RATE_HZ,
        .K = BALA_K_100HZ,
        .arm_s = BALA_ARM_S,
        .arm_lean = BALA_ARM_LEAN,
        .arm_rate = BALA_ARM_RATE,
        .arm_speed = BALA_ARM_SPEED,
        .v_cmd_max = 0.12f,
        .w_cmd_max = 2.0f,
        .learn_trim = true,
        .est_kind = BALA_EST_COMP,
        .dz_factor = BALA_DZ_FACTOR,
        .fall_lean = BALA_FALL_LEAN,
        .gain = 1.0f,
        .ramp_s = BALA_RAMP_S,
        .hot_s = BALA_HOT_S,
        .runaway_frac = BALA_RUNAWAY_FRAC,
        .dt_max_periods = BALA_DT_MAX_PERIODS,
        .i2c_fail_max = BALA_I2C_FAIL_MAX,
        .trim_step = BALA_TRIM_STEP_DEG * BALA_DEG,
        .trim_max = BALA_TRIM_MAX_DEG * BALA_DEG,
        .trim_rate = BALA_TRIM_RATE_DPS * BALA_DEG,
        .trim_freeze = BALA_TRIM_FREEZE_LEAN,
        .capture_s = 2.0f,
    };
    bala_ctrl_cfg_t cfg = k;
    cfg.model = bala_model_default();
    cfg.frame = bala_frame_default();
    return cfg;
}

int bala_ctrl_cfg_solve(bala_ctrl_cfg_t *cfg, const bala_weights_t *w)
{
    bala_model_t def = bala_model_default();
    bala_weights_t wdef = bala_weights_default();
    if (cfg->period == 1.0f / (float)BALA_K_RATE_HZ && !memcmp(&cfg->model, &def, sizeof(def)) &&
        !memcmp(w, &wdef, sizeof(wdef))) {
        const float k[BALA_NX] = BALA_K_100HZ;
        for (int i = 0; i < BALA_NX; i++) cfg->K[i] = k[i];
        return 0;
    }
#if defined(__XTENSA__) || defined(__riscv)
    /* On the board the app carries only the gains solved offline (bala_gains.h): the solver
     * costs exec memory the M5 Core does not have. Any other rate, model or weights is refused.
     * The host build keeps it, for the tests and to solve new gains offline. */
    (void)w;
    return -ENOTSUP;
#else
    return bala_model_gains(&cfg->model, w, cfg->period, cfg->K);
#endif
}

static void reset_run(bala_ctrl_t *c)
{
    ctl_slew_reset(&c->ramp, 0.0f);
    ctl_slew_reset(&c->v_slew, 0.0f);
    ctl_slew_reset(&c->w_slew, 0.0f);
    ctl_pi_reset(&c->yaw_pi);
    bala_trick_abort(&c->trick);
    c->hot_t = c->hot_still_t = 0.0f;
    c->v_slow = 0.0f;
    c->u_prev = 0.0f;
    c->moving = false;
    c->out_bal = c->out_yaw = 0.0f;
    c->lift_l = c->lift_r = 0.0f;
    c->rate_cmd = c->v_ref = 0.0f;
}

void bala_ctrl_init(bala_ctrl_t *c, const bala_ctrl_cfg_t *cfg)
{
    memset(c, 0, sizeof(*c));
    c->cfg = *cfg;
    float cap = V_CMD_VMAX_SHARE * bala_model_vmax(&cfg->model);
    if (c->cfg.v_cmd_max > cap) c->cfg.v_cmd_max = cap;
    bala_est_init(&c->est, cfg->est_kind, &cfg->model, cfg->period);
    bala_trick_init(&c->trick);
    ctl_deadzone_t dz = { .dz = cfg->model.dz * cfg->dz_factor, .w = cfg->model.dz_w,
                          .knee = DZ_KNEE, .dz_far = cfg->model.dz * DZ_FAR_FACTOR };
    c->dz = dz;
    ctl_slew_init(&c->ramp, 1.0f / cfg->ramp_s, 0.0f);
    ctl_slew_init(&c->v_slew, V_ACCEL, 0.0f);
    ctl_slew_init(&c->w_slew, W_ACCEL, 0.0f);
    ctl_pi_init(&c->yaw_pi, YAW_KP, YAW_KI, 1.0f);
    c->gain = cfg->gain;
    c->mode = BALA_CALIB;
}

static void zero_out(bala_ctrl_out_t *o, bool computed)
{
    memset(o, 0, sizeof(*o));
    o->computed = computed;
}

/* No fault needs a relaunch: a late step, a runaway or a few failed bus reads are a fall,
 * cleared by standing the robot up and holding it calm again. */
static void fault(bala_ctrl_t *c, bala_fault_t f)
{
    c->mode = BALA_FALLEN;
    c->fault = f;
    reset_run(c);
}

static void capture_step(bala_ctrl_t *c, const bala_ctrl_in_t *in)
{
    if (c->cap != BALA_CAP_BUSY) return;
    float lean = c->est.lean;
    if (in->motors_enabled) c->cap = BALA_CAP_MOTORS;
    else if (fabsf(c->est.rate) >= c->cfg.arm_rate) c->cap = BALA_CAP_MOVING;
    else if (fabsf(lean) > c->cfg.trim_max) c->cap = BALA_CAP_LEAN;
    else {
        c->cap_sum += lean * in->dt;
        c->cap_t += in->dt;
        if (c->cap_t < c->cfg.capture_s) return;
        c->cap_deg = c->cap_sum / c->cap_t / BALA_DEG;
        bala_ctrl_trim_capture_deg(c, c->cap_deg);
        c->cap = BALA_CAP_OK;
    }
}

void bala_ctrl_capture_start(bala_ctrl_t *c)
{
    c->cap = BALA_CAP_BUSY;
    c->cap_t = c->cap_sum = 0.0f;
}

static bool calm(const bala_ctrl_t *c)
{
    return fabsf(c->est.lean) < c->cfg.arm_lean && fabsf(c->est.rate) < c->cfg.arm_rate &&
           fabsf(c->est.v) < c->cfg.arm_speed;
}

static void drive(bala_ctrl_t *c, const bala_ctrl_in_t *in, bala_ctrl_out_t *out)
{
    const bala_ctrl_cfg_t *cfg = &c->cfg;
    float dt = in->dt;
    float lean = c->est.lean;

    float yaw_cmd = in->turn * cfg->w_cmd_max;
    float v_man = in->speed * cfg->v_cmd_max;
    float t_rate = 0.0f, t_speed = 0.0f;
    bool trick_on = c->trick.id != BALA_TRICK_NONE;
    if (trick_on) {
        if (fabsf(in->turn) > 0.1f || fabsf(in->speed) > 0.05f) {
            bala_trick_abort(&c->trick);
            trick_on = false;
        } else {
            trick_on = bala_trick_step(&c->trick, c->est.heading, c->est.x, dt, &t_rate, &t_speed);
        }
    }
    if (trick_on) { yaw_cmd = t_rate; v_man = t_speed; }

    float v_ref = ctl_slew_step(&c->v_slew, v_man, dt);
    float rate_ref = ctl_slew_step(&c->w_slew, yaw_cmd, dt);
    c->v_slow += (c->est.v - c->v_slow) * dt / (LEASH_TAU_S + dt);
    if (fabsf(v_ref) > SPEED_EPS || fabsf(v_man) > SPEED_EPS) {
        c->p_ref = c->est.x;
        c->moving = true;
    } else if (c->moving) {
        c->p_ref = c->est.x;
        c->moving = false;
    } else {
        float fast = ctl_clampf((fabsf(c->v_slow) - LEASH_SLOW) / (LEASH_FAST - LEASH_SLOW), 0.0f, 1.0f);
        float leash = LEASH_LONG_M + (LEASH_SHORT_M - LEASH_LONG_M) * fast;
        c->p_ref = ctl_clampf(c->p_ref, c->est.x - leash, c->est.x + leash);
    }

    bool dragged = !c->moving && fabsf(c->est.x - c->p_ref) >= 0.99f * LEASH_SHORT_M;

    float vmax = bala_model_vmax(&cfg->model);
    float share = fabsf(v_ref) / vmax;
    c->u_ff = v_ref == 0.0f ? 0.0f : copysignf(cfg->model.dz + (1.0f - cfg->model.dz) * share * share, v_ref);
    float trim = c->trim_user + c->trim_learned;
    float z[BALA_NX] = { c->est.x, c->est.v, lean, c->est.rate, c->u_prev };
    float ref[BALA_NX] = { c->p_ref, v_ref, trim, 0.0f, c->u_ff };
    float k[BALA_NX];
    for (int i = 0; i < BALA_NX; i++) k[i] = cfg->K[i] * c->gain;
    float u_raw = c->u_ff + ctl_sfb(k, z, ref, BALA_NX);
    bool sat = fabsf(u_raw) >= 1.0f;
    float gain = ctl_slew_step(&c->ramp, 1.0f, dt);
    float u_bal = ctl_clampf(u_raw, -1.0f, 1.0f) * gain;

    float head = ctl_headroom(u_bal, 1.0f);
    float w_ff = rate_ref / bala_model_yaw_gain(&cfg->model);
    c->yaw_pi.limit = head > 1e-4f ? head : 1e-4f;
    float w_raw = w_ff;
    float pi_integ = c->yaw_pi.integ;
    w_raw += ctl_pi_step(&c->yaw_pi, rate_ref - c->est.turn_rate, dt);
    float w = ctl_clampf(w_raw, -head, head);
    if (sat || fabsf(w_raw) > head) c->yaw_pi.integ = pi_integ;

    c->u_prev = u_bal;
    c->out_bal = u_bal;
    c->out_yaw = w;
    c->v_ref = v_ref;
    c->rate_cmd = rate_ref;

    bool ceiling = fabsf(c->est.v) > cfg->runaway_frac * vmax;
    bool hot = sat || ceiling;
    c->hot_t = hot ? c->hot_t + dt : 0.0f;
    c->hot_lo = fminf(c->hot_lo, lean);
    c->hot_hi = fmaxf(c->hot_hi, lean);
    if (!ceiling || c->hot_hi - c->hot_lo > HOT_LEAN) {
        c->hot_still_t = 0.0f;
        c->hot_lo = c->hot_hi = lean;
    } else {
        c->hot_still_t += dt;
    }

    c->still_t = fabsf(c->est.rate) < cfg->arm_rate ? c->still_t + dt : 0.0f;
    bool learn_ok = cfg->learn_trim && !sat && !trick_on && !c->moving &&
                    fabsf(in->speed) < SPEED_EPS && fabsf(in->turn) < SPEED_EPS &&
                    (fabsf(lean - trim) < cfg->trim_freeze || c->still_t >= cfg->arm_s || dragged) && gain >= 1.0f;
    if (learn_ok) {
        float rate = ctl_clampf(-TRIM_KP_RAD * (c->est.x - c->p_ref), -cfg->trim_rate, cfg->trim_rate);
        c->trim_learned = ctl_clampf(c->trim_learned + rate * dt, -cfg->trim_max, cfg->trim_max);
    }

    out->computed = true;
    out->saturated = sat;
    out->u_l = u_bal + w;
    out->u_r = u_bal - w;
    float al = dt / (LIFT_TAU_S + dt);
    bool lift = cfg->dz_factor > 0.0f;
    c->lift_l += al * ((lift ? ctl_deadzone_comp(&c->dz, out->u_l) - out->u_l : 0.0f) - c->lift_l);
    c->lift_r += al * ((lift ? ctl_deadzone_comp(&c->dz, out->u_r) - out->u_r : 0.0f) - c->lift_r);
    out->c_l = ctl_clampf(out->u_l + c->lift_l, -1.0f, 1.0f);
    out->c_r = ctl_clampf(out->u_r + c->lift_r, -1.0f, 1.0f);
    bala_frame_motors(&cfg->frame, out->c_l, out->c_r, &out->m0, &out->m1);
    c->held = *out;
    c->held_bal = u_bal;
}

static void coast(bala_ctrl_t *c, bala_ctrl_out_t *out)
{
    float f = ctl_clampf((GAP_ZERO_S - c->gap_s) / (GAP_ZERO_S - GAP_HOLD_S), 0.0f, 1.0f);
    out->computed = true;
    out->u_l = c->held.u_l * f;
    out->u_r = c->held.u_r * f;
    out->c_l = c->held.c_l * f;
    out->c_r = c->held.c_r * f;
    bala_frame_motors(&c->cfg.frame, out->c_l, out->c_r, &out->m0, &out->m1);
    c->u_prev = c->held_bal * f;
}

void bala_ctrl_step(bala_ctrl_t *c, const bala_ctrl_in_t *now, bala_ctrl_out_t *out)
{
    zero_out(out, false);

    if (!now->i2c_ok || now->write_dead) {
        if (now->dt > 0.0f) c->gap_s += now->dt;
        if (now->write_dead || ++c->i2c_fails >= c->cfg.i2c_fail_max) {
            fault(c, BALA_FAULT_I2C);
            out->computed = true;
        } else if (c->mode == BALA_RUN && !now->motors_enabled) {
            c->mode = BALA_IDLE;
            reset_run(c);
            out->computed = true;
        } else if (c->mode == BALA_RUN) {
            coast(c, out);
        }
        return;
    }
    c->i2c_fails = 0;
    float gap = c->gap_s;
    c->gap_s = 0.0f;
    if (!(now->dt > 0.0f) || now->dt > c->cfg.dt_max_periods * c->cfg.period) {
        fault(c, BALA_FAULT_DT);
        out->computed = true;
        return;
    }
    /* The counts and the turn of the body cover the missed periods too. */
    bala_ctrl_in_t whole = *now;
    if (gap + now->dt > GAP_LOST_S) c->est.primed = false;
    else whole.dt += gap;
    const bala_ctrl_in_t *in = &whole;

    zero_out(out, true);
    bala_est_step(&c->est, &in->imu, in->left_counts, in->right_counts, in->dt);
    if (!isfinite(c->est.lean) || !isfinite(c->est.rate) || !isfinite(c->est.x) || !isfinite(c->est.v)) {
        fault(c, BALA_FAULT_NONFINITE);
        return;
    }
    capture_step(c, in);

    if (!in->motors_enabled) {
        if (c->mode == BALA_ARMING || c->mode == BALA_RUN) c->mode = BALA_IDLE;
        reset_run(c);
        if (c->mode == BALA_CALIB && in->calibrated) c->mode = BALA_IDLE;
        return;
    }

    if (c->mode == BALA_IDLE && calm(c)) {
        c->mode = BALA_ARMING;
        c->arm_t = 0.0f;
    }
    switch (c->mode) {
    case BALA_CALIB:
        if (in->calibrated) c->mode = BALA_IDLE;
        return;
    case BALA_IDLE:
        return;
    case BALA_ARMING:
        if (!calm(c)) { c->mode = BALA_IDLE; return; }
        c->arm_t += in->dt;
        if (c->arm_t < c->cfg.arm_s - 1e-4f) return;
        reset_run(c);
        c->p_ref = c->est.x;
        c->mode = BALA_RUN;
        c->fault = BALA_FAULT_NONE;
        break;
    case BALA_FALLEN:
        if (fabsf(c->est.lean) < 0.5f * c->cfg.fall_lean) c->mode = BALA_IDLE;
        return;
    case BALA_RUN:
        break;
    case BALA_FAULT:
        return;
    }

    if (fabsf(c->est.lean) > c->cfg.fall_lean) {
        c->mode = BALA_FALLEN;
        reset_run(c);
        return;
    }
    drive(c, in, out);
    if (c->hot_still_t >= c->cfg.hot_s || c->hot_t >= HOT_PUSHED * c->cfg.hot_s) {
        fault(c, BALA_FAULT_RUNAWAY);
        zero_out(out, true);
    }
}

bala_trick_reason_t bala_ctrl_trick(bala_ctrl_t *c, bala_trick_id_t id)
{
    float frac = c->est.v / c->cfg.v_cmd_max;
    bala_trick_reason_t r = bala_trick_check(c->mode == BALA_RUN, c->est.lean, frac,
                                             c->trick.id != BALA_TRICK_NONE, id);
    if (r == BALA_TRICK_OK) bala_trick_start(&c->trick, id, c->est.heading, c->est.x);
    return r;
}

void bala_ctrl_trick_abort(bala_ctrl_t *c)
{
    bala_trick_abort(&c->trick);
}

void bala_ctrl_trim_step(bala_ctrl_t *c, int steps)
{
    bala_ctrl_trim_set_deg(c, bala_ctrl_trim_user_deg(c) + (float)steps * c->cfg.trim_step / BALA_DEG);
}

void bala_ctrl_trim_set_deg(bala_ctrl_t *c, float user_deg)
{
    c->trim_user = ctl_clampf(user_deg * BALA_DEG, -c->cfg.trim_max, c->cfg.trim_max);
}

void bala_ctrl_trim_capture_deg(bala_ctrl_t *c, float lean_deg)
{
    bala_ctrl_trim_set_deg(c, lean_deg);
    c->trim_learned = 0.0f;
}

float bala_ctrl_trim_user_deg(const bala_ctrl_t *c)
{
    return c->trim_user / BALA_DEG;
}

float bala_ctrl_gain(const bala_ctrl_t *c)
{
    return c->gain;
}

float bala_ctrl_trim_learned_deg(const bala_ctrl_t *c)
{
    return c->trim_learned / BALA_DEG;
}

float bala_ctrl_trim_deg(const bala_ctrl_t *c)
{
    return (c->trim_user + c->trim_learned) / BALA_DEG;
}

const char *bala_mode_name(bala_mode_t m)
{
    static const char *const n[] = { "CALIB", "IDLE", "ARMING", "RUN", "FALLEN", "FAULT" };
    return (unsigned)m < 6 ? n[m] : "?";
}

const char *bala_fault_name(bala_fault_t f)
{
    static const char *const n[] = { "none", "dt", "i2c", "runaway", "nonfinite" };
    return (unsigned)f < 5 ? n[f] : "?";
}
