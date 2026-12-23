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

/* The dead-zone lift in units of the modelled dead zone: tuned in test_bala_sim over the
 * +-50% dead-zone box (a lift well above the nominal costs little chatter, a lift below
 * the real dead zone leaves a hunting band). */
#define BALA_DZ_FACTOR        1.92f
#define BALA_DZ_FACTOR_MILLI  1920

typedef struct {
    /* body: the Core and the base without the wheels */
    float m_body;       /* kg    assumed: Core 0.15 kg + base and battery, M5Stack's published weights */
    float l_com;        /* m     assumed: centre of mass above the axle, half the stack height */
    float i_body;       /* kg m2 assumed: a 0.04 m radius of gyration about the centre of mass */
    /* wheels, both together */
    float m_wheels;     /* kg    assumed: two 65 mm wheels */
    float i_wheels;     /* kg m2 assumed: wheels plus the gearbox's reflected rotor inertia (all of it, when i_rotor is 0) */
    float i_rotor;      /* kg m2 reflected rotor inertia, both motors: it turns with the wheel relative to the body, so it
                         * is carried by the body equation and the coupling term; 0 keeps the whole of i_wheels on the
                         * wheel's rotation over the ground */
    float r_wheel;      /* m     assumed: 65 mm wheel diameter */
    /* drive, both motors together, at full command */
    float t_stall;      /* N m   assumed: N20 gear motors on a 2S pack, stall at the wheels */
    float w_noload;     /* rad/s assumed: about 190 rpm at the wheels, unloaded */
    float counts_rev;   /* counts per wheel revolution, assumed: a 12-count encoder behind a 1:~170 gear */
    /* dead zone of the drive, in command units */
    float dz;           /* assumed: the base does not turn below PWM ~30/255 */
    float dz_w;         /* assumed: ramp width of the continuous compensation, chosen in test_bala_sim */
    /* yaw */
    float track;        /* m     assumed: the wheels' distance apart */
    float yaw_tau;      /* s     assumed: first-order lag of the yaw rate behind the wheel difference */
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
