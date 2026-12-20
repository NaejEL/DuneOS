#pragma once

/*
 * State estimation: lean, lean rate, ground position and speed.
 *
 * Phase lag costs balance, so the chain is short. The accelerometer reaches the
 * estimator through the IMU's own low-pass only. With BALA_EST_COMP, the default, the
 * lean is the complementary filter's output and the lean rate is the gyro, already
 * bias-calibrated; with BALA_EST_KALMAN the lean is the Kalman output with nothing
 * after it and the lean rate is the gyro minus the Kalman bias. The wheel speed, which the base only gives as counts since the last read, takes
 * one first-order low-pass; the position is the cumulative counts.
 */

#include <stdbool.h>

#include "bala_frame.h"
#include "bala_model.h"
#include "duneos/control.h"

typedef enum { BALA_EST_KALMAN = 0, BALA_EST_COMP = 1 } bala_est_kind_t;

/* The accelerometer is not used while |a| differs from 1 g by more than this. */
#define BALA_ACC_GATE_G     0.15f
#define BALA_SPEED_FC_HZ    15.0f

typedef struct {
    bala_est_kind_t kind;
    ctl_kalman_t    kf;
    ctl_comp_t      cf;
    ctl_lpf_t       vlpf;
    float r_wheel, m_per_count;
    float enc_m;        /* wheel travel relative to the body, m */
    float lean;         /* rad */
    float rate;         /* rad/s */
    float x;            /* ground position, m */
    float v;            /* ground speed, m/s */
    float turn_rate;    /* rad/s, positive turning right */
    float heading;      /* rad, positive turning right */
    bool  primed;
} bala_est_t;

void bala_est_init(bala_est_t *e, bala_est_kind_t kind, const bala_model_t *m, float dt);
void bala_est_step(bala_est_t *e, const bala_frame_out_t *imu, int left_counts,
                   int right_counts, float dt);
