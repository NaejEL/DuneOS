#pragma once

/*
 * libcontrol — the control and estimation blocks of a small robot, as pure C.
 *
 * Every block is a struct the caller owns, an init or reset function and a step
 * function. Nothing here allocates, keeps a writable static, reads a clock or does
 * I/O, so the same source runs in an app and in a host test. Float only. Units are
 * the caller's, stated per block; a block never converts between degrees and
 * radians, so give it one consistent set.
 *
 * Link $SDK/control/control.c.
 */

#include <stdbool.h>
#include <stdint.h>

/* ----- saturation helpers ------------------------------------------------ */

float ctl_clampf(float x, float lo, float hi);
float ctl_signf(float x);                           /* -1, 0 or +1 */
bool  ctl_is_sat(float x, float lo, float hi);      /* x is at or past a limit */

/* What a secondary term may still add once a primary one took |u| of `limit`:
 * max(0, limit - |u|). The primary is never clipped to make room. */
float ctl_headroom(float u_primary, float limit);

/* ----- first-order low-pass ---------------------------------------------- */

typedef struct { float alpha; float y; } ctl_lpf_t;

/* y += alpha * (x - y), alpha = dt / (dt + 1 / (2 pi fc)). Starts at y = 0. */
void  ctl_lpf_init(ctl_lpf_t *f, float fc_hz, float dt);
void  ctl_lpf_reset(ctl_lpf_t *f, float y);
float ctl_lpf_step(ctl_lpf_t *f, float x);

/* ----- slew (rate) limiter and ramp -------------------------------------- */

/* The output moves towards the target by at most rate * dt per step (rate in
 * output units per second) and lands on it exactly: a change of D takes
 * ceil(D / (rate * dt)) steps and never overshoots. A ramp is a slew from 0. */
typedef struct { float rate; float y; } ctl_slew_t;

void  ctl_slew_init(ctl_slew_t *s, float rate, float y0);
void  ctl_slew_reset(ctl_slew_t *s, float y);
float ctl_slew_step(ctl_slew_t *s, float target, float dt);

/* ----- PID ---------------------------------------------------------------- */

/*
 * u = kp * e + I - kd * d(measurement)/dt, e = setpoint - measurement, clamped to
 * [out_min, out_max]. The derivative acts on the measurement, so a setpoint step
 * gives no kick; d_tau (s) low-passes it, 0 leaves it raw. I += ki * e * dt, and
 * is not integrated while the output is saturated and the error pushes further
 * into the limit (conditional integration), so the output leaves the limit within
 * a step or two of the error reversing. ki is in output per (error * second).
 */
typedef struct {
    float kp, ki, kd;
    float out_min, out_max;
    float d_tau;
    float integ;
    float d_filt;
    float prev_meas;
    bool  primed;
} ctl_pid_t;

void  ctl_pid_init(ctl_pid_t *p, float kp, float ki, float kd,
                   float out_min, float out_max, float d_tau);
void  ctl_pid_reset(ctl_pid_t *p);
float ctl_pid_step(ctl_pid_t *p, float setpoint, float meas, float dt);

/* Clamped PI on an error already formed by the caller, same anti-windup. */
typedef struct {
    float kp, ki;
    float limit;     /* output in [-limit, +limit] */
    float integ;
} ctl_pi_t;

void  ctl_pi_init(ctl_pi_t *p, float kp, float ki, float limit);
void  ctl_pi_reset(ctl_pi_t *p);
float ctl_pi_step(ctl_pi_t *p, float err, float dt);

/* ----- complementary filter ---------------------------------------------- */

/* angle = a * (angle + rate * dt) + (1 - a) * acc_angle, a = tau / (tau + dt).
 * Gain 1 from the accelerometer angle at DC, gyro rate at frequencies above
 * 1 / (2 pi tau). The first step snaps to the accelerometer angle. */
typedef struct { float tau; float angle; bool primed; } ctl_comp_t;

void  ctl_comp_init(ctl_comp_t *c, float tau_s);
void  ctl_comp_reset(ctl_comp_t *c, float angle);
float ctl_comp_step(ctl_comp_t *c, float acc_angle, float rate, float dt);

/* ----- Kalman filter: angle and gyro bias --------------------------------- */

/*
 * State (angle, bias). Predict: angle += (rate - bias) * dt. Update with an angle
 * measurement of variance r_meas * r_scale. q_angle (angle^2 / s) and q_bias
 * (bias^2 / s) are process noise. r_scale <= 0 skips the update (the measurement
 * is gated off: the angle integrates the bias-corrected gyro); r_scale > 1 trusts
 * it less.
 */
typedef struct {
    float angle, bias;
    float P[2][2];
    float q_angle, q_bias, r_meas;
} ctl_kalman_t;

void  ctl_kalman_init(ctl_kalman_t *k, float q_angle, float q_bias, float r_meas);
void  ctl_kalman_reset(ctl_kalman_t *k, float angle, float bias);
float ctl_kalman_step(ctl_kalman_t *k, float gyro_rate, float meas_angle,
                      float dt, float r_scale);
float ctl_kalman_rate(const ctl_kalman_t *k, float gyro_rate);   /* gyro - bias */

/* ----- dead-zone compensation -------------------------------------------- */

/*
 * A drive that does nothing below a normalised command dz needs the command
 * lifted. The textbook lift sign(u) * (dz + (1 - dz) |u|) jumps at 0; this one
 * rises linearly to dz over |u| <= w, then continues linearly to 1:
 *   |u| <= w : dz * |u| / w
 *   |u| >  w : dz + (1 - dz) * (|u| - w) / (1 - w)
 * Continuous, odd, monotone, f(0) = 0, f(+-1) = +-1, Lipschitz constant
 * max(dz / w, (1 - dz) / (1 - w)). Needs 0 <= dz < 1 and 0 < w < 1.
 */
/*
 * Optional fade (knee > w): the lift dz at |u| = w is an over-lift that keeps a small command
 * moving a drive whose dead zone is uncertain. Past w it decays to the exact inverse of a dead
 * zone of dz_far, reached at |u| = knee, and follows that inverse to f(+-1) = +-1:
 *   w < |u| < knee : linear from (w, dz) to (knee, dz_far + (1 - dz_far) * knee)
 *   |u| >= knee    : dz_far + (1 - dz_far) * |u|
 * so a large command is not pushed by the over-lift. The segment is clamped to rise (dz is
 * lowered to the value at knee when it would otherwise fall). knee = 0 is the form above.
 * Lipschitz constant: the largest slope of the segments.
 */
typedef struct { float dz; float w; float knee; float dz_far; } ctl_deadzone_t;

float ctl_deadzone_comp(const ctl_deadzone_t *d, float u);
float ctl_deadzone_lipschitz(const ctl_deadzone_t *d);

/* ----- state feedback and LQR -------------------------------------------- */

#define CTL_NMAX 6

/* u = -K . (x - x_ref), n <= CTL_NMAX (0 beyond). */
float ctl_sfb(const float *K, const float *x, const float *x_ref, int n);

/*
 * Zero-order-hold discretisation of x' = Ac x + Bc u over dt, by a scaled Taylor
 * series of the augmented matrix. Ac is n x n row-major, Bc has n entries, n <=
 * CTL_NMAX. 0, or -EINVAL.
 */
int ctl_c2d(const float *Ac, const float *Bc, int n, float dt, float *Ad, float *Bd);

/*
 * Discrete LQR, one input: minimises sum x'Qx + R u^2 for x+ = A x + B u, by
 * iterating the Riccati recursion until K moves by less than tol (relative) or
 * max_iter is reached. A and Q are n x n row-major, B and K have n entries,
 * n <= CTL_NMAX, R > 0. u = -K x. Returns 0 (iterations used in *iters when not
 * NULL), -EINVAL for bad arguments, -EDOM when it did not converge (K is then
 * unspecified). Solved once at start, never inside a control loop.
 */
int ctl_lqr_dare(const float *A, const float *B, const float *Q, float R, int n,
                 float *K, int max_iter, float tol, int *iters);
