#pragma once

/*
 * The balance controller and its safety state machine, pure: measurements in,
 * wheel commands out, one call per control period. No I/O, no clock, no allocation.
 *
 *   CALIB    the IMU's gyro bias is being measured; output 0
 *   IDLE     output 0; arming starts once everything is calm and the motors are enabled
 *   ARMING   the conditions of arming are being held for arm_s; any violation refuses
 *   RUN      balancing: state feedback on (p, v, lean, rate, previous command), a yaw
 *            loop on the headroom the balance term leaves
 *   FALLEN   leaned past the fall limit; output 0 until picked up and armed again
 *   FAULT    a timing, bus or runaway fault; output 0 until the app is restarted
 *
 * "Motors enabled" is a separate flag the caller passes in and this module only
 * reads; nothing here, and nothing in bala_cmd, can set it.
 */

#include <stdbool.h>
#include <stdint.h>

#include "bala_est.h"
#include "bala_frame.h"
#include "bala_model.h"
#include "bala_trick.h"
#include "duneos/control.h"

typedef enum {
    BALA_CALIB = 0, BALA_IDLE, BALA_ARMING, BALA_RUN, BALA_FALLEN, BALA_FAULT
} bala_mode_t;

typedef enum {
    BALA_FAULT_NONE = 0, BALA_FAULT_DT, BALA_FAULT_I2C, BALA_FAULT_RUNAWAY
} bala_fault_t;

#define BALA_DEG   0.017453292f

/* Thresholds. Named constants; the limits on dt and on bus errors are not
 * configurable (bala_conf only reaches the others, within bounds). */
#define BALA_ARM_S           1.0f
#define BALA_ARM_LEAN        (10.0f * BALA_DEG)
#define BALA_ARM_RATE        (10.0f * BALA_DEG)
#define BALA_ARM_SPEED       0.10f      /* m/s */
#define BALA_FALL_LEAN       (40.0f * BALA_DEG)
#define BALA_OSC_MIN         (1.5f * BALA_DEG)
#define BALA_OSC_STEP        0.85f
#define BALA_OSC_GROWTH      1.05f      /* a swing this much bigger than the last one grows */
#define BALA_OSC_SWINGS      3
#define BALA_GAIN_MIN        0.3f
#define BALA_RAMP_S          0.25f
#define BALA_HOT_S           0.5f       /* saturated or past the speed ceiling for this long */
#define BALA_RUNAWAY_FRAC    0.9f
#define BALA_DT_MAX_PERIODS  2.5f
#define BALA_I2C_FAIL_MAX    3
#define BALA_TRIM_STEP_DEG   0.1f
#define BALA_TRIM_MAX_DEG    10.0f
#define BALA_TRIM_RATE_DPS   0.2f
#define BALA_TRIM_FREEZE_LEAN (5.0f * BALA_DEG)

typedef struct {
    float period;                 /* s */
    float K[BALA_NX];
    bala_model_t model;
    bala_frame_t frame;
    float arm_s;
    float arm_lean, arm_rate, arm_speed;
    float v_cmd_max;              /* m/s at a speed command of 1 */
    float w_cmd_max;              /* rad/s at a turn command of 1 */
    bool  learn_trim;
    bala_est_kind_t est_kind;
    float dz_factor;              /* compensation lifts to model.dz * this: over-compensating
                                   * costs a little chatter, under-compensating a limit cycle */
    float fall_lean;              /* rad: past this the robot has fallen; it re-arms below half */
    float gain;                   /* the balance gains' starting scale (the last learned one) */
    float osc_min;                /* rad: smaller swings are never treated as an oscillation */
    float osc_step;               /* the scale is multiplied by this on each growing oscillation */
} bala_ctrl_cfg_t;

typedef struct {
    bala_frame_out_t imu;         /* from bala_frame_imu */
    int   left_counts, right_counts;
    float dt;                     /* s since the last step */
    bool  i2c_ok;                 /* both reads of this period succeeded */
    bool  calibrated;             /* the gyro bias is in */
    bool  motors_enabled;
    float speed, turn;            /* -1..1, already arbitrated and slewed */
} bala_ctrl_in_t;

typedef struct {
    bool  computed;               /* false: no new output this period */
    float u_l, u_r;               /* -1..1 before dead-zone compensation */
    float c_l, c_r;               /* after it */
    int   m0, m1;                 /* PWM of the base's channels */
    bool  saturated;
} bala_ctrl_out_t;

typedef struct {
    bala_ctrl_cfg_t cfg;
    bala_est_t      est;
    bala_trick_t    trick;
    bala_mode_t     mode;
    bala_fault_t    fault;
    ctl_deadzone_t  dz;
    ctl_slew_t      ramp, v_slew, w_slew;
    ctl_pi_t        yaw_pi;
    float arm_t, hot_t, sat_t;
    int   i2c_fails;
    float p_ref, u_prev, u_ff;
    bool  moving;
    float trim_user, trim_learned;   /* rad */
    float rate_cmd, v_ref;
    float out_bal, out_yaw;
    float lift_l, lift_r;            /* the dead-zone lift, low-passed */
    float gain;                      /* the scale on K, lowered while the robot oscillates */
    float osc_peak, osc_last;        /* this half-swing's peak and the previous one, rad */
    int   osc_sign, osc_grow;        /* side of the current half-swing; growing swings in a row */
} bala_ctrl_t;

bala_ctrl_cfg_t bala_ctrl_cfg_default(void);

/* Gains for the configured rate and model: the shipped constants when they apply,
 * else the LQR solved here. 0, or -errno. */
int  bala_ctrl_cfg_solve(bala_ctrl_cfg_t *cfg, const bala_weights_t *w);

void bala_ctrl_init(bala_ctrl_t *c, const bala_ctrl_cfg_t *cfg);
void bala_ctrl_step(bala_ctrl_t *c, const bala_ctrl_in_t *in, bala_ctrl_out_t *out);

/* Whether a trick may start now, and starts it if so. */
bala_trick_reason_t bala_ctrl_trick(bala_ctrl_t *c, bala_trick_id_t id);
void bala_ctrl_trick_abort(bala_ctrl_t *c);

/* User trim in steps of BALA_TRIM_STEP_DEG, clamped to +-BALA_TRIM_MAX_DEG. */
void  bala_ctrl_trim_step(bala_ctrl_t *c, int steps);
void  bala_ctrl_trim_set_deg(bala_ctrl_t *c, float user_deg);
float bala_ctrl_trim_deg(const bala_ctrl_t *c);        /* effective: user + learned */
float bala_ctrl_trim_user_deg(const bala_ctrl_t *c);
float bala_ctrl_trim_learned_deg(const bala_ctrl_t *c);
float bala_ctrl_gain(const bala_ctrl_t *c);

const char *bala_mode_name(bala_mode_t m);
const char *bala_fault_name(bala_fault_t f);
