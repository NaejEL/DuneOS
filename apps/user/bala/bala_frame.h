#pragma once

/*
 * The robot frame: what the IMU and the base report, turned into lean, lean rate,
 * wheel travel and turn rate, and back into motor commands. Signs live here and
 * nowhere else, so the bench measurements of O0 are the only numbers that change.
 *
 * Axes are signed 1-based numbers: +1 x, -2 -y, +3 z (0 is invalid). The IMU
 * sample is on the BOARD axes (imu.axes), in m/s^2 and rad/s.
 */

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    int8_t fwd;          /* the board axis pointing the way the robot drives (the screen side) */
    int8_t up;           /* the board axis pointing up when it stands */
    int8_t gyro_sign;    /* +1: a positive rotation about fwd x up tips the robot backwards */
    int8_t yaw_sign;     /* +1: right-hand rule about up, so clockwise from above is negative */
    int8_t motor_sign;   /* +1: PWM + drives both wheels forward */
    int8_t swap;         /* 0: channel 0 is the left wheel, 1: channel 1 is */
} bala_frame_t;

typedef struct {
    float lean;          /* rad, from the accelerometer alone, positive forward */
    float acc_norm;      /* g */
    float lean_rate;     /* rad/s, positive forward */
    float turn_rate;     /* rad/s, positive turning right (clockwise from above) */
} bala_frame_out_t;

/* Measured 2026-12-19: 1 g on chip Z upright, Y negative leaning towards the
 * screen (so the screen side is +y), the axle on gyro X. motor_sign, swap and
 * yaw_sign are assumed until the O0 session. */
bala_frame_t bala_frame_default(void);
bool         bala_frame_valid(const bala_frame_t *f);

void bala_frame_imu(const bala_frame_t *f, const float accel[3], const float gyro[3],
                    bala_frame_out_t *out);

/* Raw base counts (e0, e1) to wheel travel, positive forward. The channels are
 * mirrored: PWM + on both gives e0 < 0 and e1 > 0. */
void bala_frame_counts(const bala_frame_t *f, int e0, int e1, int *left, int *right);

/* Normalised wheel commands (positive forward, -1..1) to the PWM of channels 0 and 1. */
void bala_frame_motors(const bala_frame_t *f, float left, float right, int *m0, int *m1);

/* The robot's own axis (a unit vector on the board axes) for a signed axis. */
void bala_frame_axis(int8_t signed_axis, float v[3]);

bool bala_frame_parse_axis(const char *s, int8_t *out);
const char *bala_frame_axis_name(int8_t signed_axis);
