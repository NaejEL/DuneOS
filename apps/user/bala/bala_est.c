#include "bala_est.h"

#define TWO_PI 6.2831853f

/* rad^2/s, (rad/s)^2/s and rad^2: process noise of the angle and of the gyro bias, and
 * the variance of an accelerometer lean that is about 5.7 deg (0.1 rad) off by the robot's
 * own acceleration (the dominant error while balancing). */
#define KF_Q_ANGLE  1.0e-6f
#define KF_Q_BIAS   1.0e-8f
#define KF_R_MEAS   1.0e-2f
#define CF_TAU_S    1.5f
/* The gyro's bias is calibrated before the filter starts, so it begins nearly known. */
#define KF_P0_ANGLE 0.05f
#define KF_P0_BIAS  1.0e-6f

void bala_est_init(bala_est_t *e, bala_est_kind_t kind, const bala_model_t *m, float dt)
{
    e->kind = kind;
    ctl_kalman_init(&e->kf, KF_Q_ANGLE, KF_Q_BIAS, KF_R_MEAS);
    ctl_comp_init(&e->cf, CF_TAU_S);
    ctl_lpf_init(&e->vlpf, BALA_SPEED_FC_HZ, dt);
    e->r_wheel = m->r_wheel;
    e->m_per_count = TWO_PI * m->r_wheel / m->counts_rev;
    e->enc_m = 0.0f;
    e->lean = e->rate = e->x = e->v = e->heading = e->turn_rate = 0.0f;
    e->primed = false;
}

static float acc_r_scale(float acc_norm)
{
    float dev = acc_norm > 1.0f ? acc_norm - 1.0f : 1.0f - acc_norm;
    return dev > BALA_ACC_GATE_G ? 0.0f : 1.0f;
}

void bala_est_step(bala_est_t *e, const bala_frame_out_t *imu, int left_counts,
                   int right_counts, float dt)
{
    if (!e->primed) {
        ctl_kalman_reset(&e->kf, imu->lean, 0.0f);
        e->kf.P[0][0] = KF_P0_ANGLE;
        e->kf.P[1][1] = KF_P0_BIAS;
        ctl_comp_reset(&e->cf, imu->lean);
        e->primed = true;
    }

    if (e->kind == BALA_EST_KALMAN) {
        e->lean = ctl_kalman_step(&e->kf, imu->lean_rate, imu->lean, dt,
                                  acc_r_scale(imu->acc_norm));
        e->rate = ctl_kalman_rate(&e->kf, imu->lean_rate);
    } else {
        float dev = imu->acc_norm > 1.0f ? imu->acc_norm - 1.0f : 1.0f - imu->acc_norm;
        if (dev > BALA_ACC_GATE_G) {
            e->cf.angle += imu->lean_rate * dt;
            e->lean = e->cf.angle;
        } else {
            e->lean = ctl_comp_step(&e->cf, imu->lean, imu->lean_rate, dt);
        }
        e->rate = imu->lean_rate;
    }

    float counts = 0.5f * (float)(left_counts + right_counts);
    e->enc_m += counts * e->m_per_count;
    float v_enc = ctl_lpf_step(&e->vlpf, counts * e->m_per_count / dt);
    /* The encoders count against the chassis; the ground position adds the lean. */
    e->x = e->enc_m + e->r_wheel * e->lean;
    e->v = v_enc + e->r_wheel * e->rate;
    e->turn_rate = imu->turn_rate;
    e->heading += imu->turn_rate * dt;
}
