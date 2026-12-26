#pragma once

/*
 * The plant: a wheeled inverted pendulum on two geared DC motors, in SI units, and
 * the state-feedback gains derived from it.
 *
 * State x = (p, v, theta, omega): p the ground position of the axle (m), v its speed
 * (m/s), theta the lean from vertical (rad, positive forward), omega its rate (rad/s).
 * The input u is the normalised command in -1..1 (1 = full PWM) after dead-zone
 * compensation, shared by both wheels. The controller sees the delay of one period
 * between a measurement and the command it caused, so the gains are for the state
 * (p, v, theta, omega, u_previous).
 */

#include <stdbool.h>

#define BALA_NX  5

/* The dead-zone lift in units of the modelled dead zone, found on the robot. */
#define BALA_DZ_FACTOR        1.2f
#define BALA_DZ_FACTOR_MILLI  1200

/*
 * Each field is measured (a person measured the robot), documented (a manufacturer's page), fitted to recordings, or
 * assumed. Only ratios of masses, inertias and torques enter the gains (docs/dev/bala.md).
 */
typedef struct {
    /* body: the Core and the base without the wheels */
    float m_body;       /* documented: 0.155 kg in all, one sixth of it the wheels (assumed) */
    float l_com;        /* assumed: height of the centre of mass above the axle */
    float i_body;       /* fitted: about the centre of mass, from falls with the motors off */
    /* wheels, both together */
    float m_wheels;     /* assumed: one sixth of the mass */
    float i_wheels;     /* assumed: two solid wheels, without the rotors */
    float i_rotor;      /* fitted: the motors' rotors seen at the wheel; they turn with the wheel relative to the body */
    float r_wheel;      /* measured */
    /* drive, both motors together, at full command */
    float t_stall;      /* fitted, on the body hung by its wheels */
    float w_noload;     /* fitted: the linear equivalent of the drag at the speeds of a balancing robot */
    float w_top;        /* fitted: the free wheel's speed at full command, behind the speed cap and the runaway rule */
    float counts_rev;   /* measured: encoder counts a turn */
    /* dead zone of the drive, in command units */
    float dz;           /* fitted */
    float dz_w;         /* assumed: width of the compensation's ramp */
    /* yaw */
    float track;        /* measured: wheel centre to wheel centre */
    float yaw_tau;      /* assumed: lag of the yaw rate behind the wheel difference */
} bala_model_t;

typedef struct { float q_p, q_v, q_th, q_w, r; } bala_weights_t;

bala_model_t   bala_model_default(void);
bala_weights_t bala_weights_default(void);

/* Largest speed the drive reaches: the speed ceiling of the runaway rule. */
float bala_model_vmax(const bala_model_t *m);

/* Wheel speed one unit of yaw command w adds to a wheel, as yaw rate (rad/s per w). */
float bala_model_yaw_gain(const bala_model_t *m);

/* The continuous-time linearisation about upright, n = 4. */
void bala_model_linear(const bala_model_t *m, float Ac[16], float Bc[4]);

/* Discrete LQR gains K[BALA_NX] for u = -K . (p, v, theta, omega, u_previous) at
 * period dt. 0, or -errno (-EDOM: the Riccati iteration did not converge). */
int bala_model_gains(const bala_model_t *m, const bala_weights_t *w, float dt, float K[BALA_NX]);
