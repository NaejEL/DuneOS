/* libcontrol — see <duneos/control.h>. */

#include "duneos/control.h"

#include <errno.h>
#include <math.h>
#include <stddef.h>

#define CTL_TWO_PI 6.2831853f

float ctl_clampf(float x, float lo, float hi)
{
    if (x < lo) return lo;
    if (x > hi) return hi;
    return x;
}

float ctl_signf(float x)
{
    return x > 0.0f ? 1.0f : (x < 0.0f ? -1.0f : 0.0f);
}

bool ctl_is_sat(float x, float lo, float hi)
{
    return x <= lo || x >= hi;
}

float ctl_headroom(float u_primary, float limit)
{
    float h = limit - fabsf(u_primary);
    return h > 0.0f ? h : 0.0f;
}

/* ----- low-pass ----------------------------------------------------------- */

void ctl_lpf_init(ctl_lpf_t *f, float fc_hz, float dt)
{
    float rc = 1.0f / (CTL_TWO_PI * fc_hz);
    f->alpha = dt / (dt + rc);
    f->y = 0.0f;
}

void ctl_lpf_reset(ctl_lpf_t *f, float y)
{
    f->y = y;
}

float ctl_lpf_step(ctl_lpf_t *f, float x)
{
    f->y += f->alpha * (x - f->y);
    return f->y;
}

/* ----- slew --------------------------------------------------------------- */

void ctl_slew_init(ctl_slew_t *s, float rate, float y0)
{
    s->rate = rate;
    s->y = y0;
}

void ctl_slew_reset(ctl_slew_t *s, float y)
{
    s->y = y;
}

float ctl_slew_step(ctl_slew_t *s, float target, float dt)
{
    float step = s->rate * dt;
    float d = target - s->y;
    /* The float sum of n steps drifts from the target by about n ulp; without
     * this slack the last step is repeated once more. */
    if (fabsf(d) <= step * 1.001f) s->y = target;
    else s->y += d > 0.0f ? step : -step;
    return s->y;
}

/* ----- PID / PI ----------------------------------------------------------- */

void ctl_pid_init(ctl_pid_t *p, float kp, float ki, float kd,
                  float out_min, float out_max, float d_tau)
{
    p->kp = kp; p->ki = ki; p->kd = kd;
    p->out_min = out_min; p->out_max = out_max;
    p->d_tau = d_tau;
    ctl_pid_reset(p);
}

void ctl_pid_reset(ctl_pid_t *p)
{
    p->integ = 0.0f;
    p->d_filt = 0.0f;
    p->prev_meas = 0.0f;
    p->primed = false;
}

float ctl_pid_step(ctl_pid_t *p, float setpoint, float meas, float dt)
{
    float e = setpoint - meas;
    float d_raw = 0.0f;
    if (p->primed && dt > 0.0f) d_raw = (meas - p->prev_meas) / dt;
    p->prev_meas = meas;
    p->primed = true;
    if (p->d_tau > 0.0f) p->d_filt += (dt / (p->d_tau + dt)) * (d_raw - p->d_filt);
    else p->d_filt = d_raw;

    float pd = p->kp * e - p->kd * p->d_filt;
    float u = pd + p->integ;
    bool pushing = (u >= p->out_max && e > 0.0f) || (u <= p->out_min && e < 0.0f);
    if (!pushing) {
        p->integ = ctl_clampf(p->integ + p->ki * e * dt, p->out_min, p->out_max);
        u = pd + p->integ;
    }
    return ctl_clampf(u, p->out_min, p->out_max);
}

void ctl_pi_init(ctl_pi_t *p, float kp, float ki, float limit)
{
    p->kp = kp; p->ki = ki; p->limit = limit;
    p->integ = 0.0f;
}

void ctl_pi_reset(ctl_pi_t *p)
{
    p->integ = 0.0f;
}

float ctl_pi_step(ctl_pi_t *p, float err, float dt)
{
    float u = p->kp * err + p->integ;
    bool pushing = (u >= p->limit && err > 0.0f) || (u <= -p->limit && err < 0.0f);
    if (!pushing) {
        p->integ = ctl_clampf(p->integ + p->ki * err * dt, -p->limit, p->limit);
        u = p->kp * err + p->integ;
    }
    return ctl_clampf(u, -p->limit, p->limit);
}

/* ----- complementary ------------------------------------------------------ */

void ctl_comp_init(ctl_comp_t *c, float tau_s)
{
    c->tau = tau_s;
    c->angle = 0.0f;
    c->primed = false;
}

void ctl_comp_reset(ctl_comp_t *c, float angle)
{
    c->angle = angle;
    c->primed = true;
}

float ctl_comp_step(ctl_comp_t *c, float acc_angle, float rate, float dt)
{
    if (!c->primed) {
        c->angle = acc_angle;
        c->primed = true;
        return c->angle;
    }
    float a = c->tau / (c->tau + dt);
    c->angle = a * (c->angle + rate * dt) + (1.0f - a) * acc_angle;
    return c->angle;
}

/* ----- Kalman ------------------------------------------------------------- */

void ctl_kalman_init(ctl_kalman_t *k, float q_angle, float q_bias, float r_meas)
{
    k->q_angle = q_angle;
    k->q_bias = q_bias;
    k->r_meas = r_meas;
    ctl_kalman_reset(k, 0.0f, 0.0f);
}

void ctl_kalman_reset(ctl_kalman_t *k, float angle, float bias)
{
    k->angle = angle;
    k->bias = bias;
    k->P[0][0] = 1.0f; k->P[0][1] = 0.0f;
    k->P[1][0] = 0.0f; k->P[1][1] = 1.0f;
}

float ctl_kalman_rate(const ctl_kalman_t *k, float gyro_rate)
{
    return gyro_rate - k->bias;
}

float ctl_kalman_step(ctl_kalman_t *k, float gyro_rate, float meas_angle,
                      float dt, float r_scale)
{
    k->angle += dt * (gyro_rate - k->bias);
    k->P[0][0] += dt * (dt * k->P[1][1] - k->P[0][1] - k->P[1][0] + k->q_angle);
    k->P[0][1] -= dt * k->P[1][1];
    k->P[1][0] -= dt * k->P[1][1];
    k->P[1][1] += k->q_bias * dt;

    if (r_scale <= 0.0f) return k->angle;

    float s = k->P[0][0] + k->r_meas * r_scale;
    float k0 = k->P[0][0] / s;
    float k1 = k->P[1][0] / s;
    float y = meas_angle - k->angle;
    k->angle += k0 * y;
    k->bias += k1 * y;

    float p00 = k->P[0][0], p01 = k->P[0][1];
    k->P[0][0] -= k0 * p00;
    k->P[0][1] -= k0 * p01;
    k->P[1][0] -= k1 * p00;
    k->P[1][1] -= k1 * p01;
    return k->angle;
}

/* ----- dead zone ---------------------------------------------------------- */

float ctl_deadzone_comp(const ctl_deadzone_t *d, float u)
{
    float a = fabsf(u);
    if (a > 1.0f) a = 1.0f;
    float f;
    if (d->knee > d->w) {
        float at_knee = d->dz_far + (1.0f - d->dz_far) * d->knee;
        float peak = d->dz < at_knee ? d->dz : at_knee;
        if (a <= d->w)         f = peak * a / d->w;
        else if (a < d->knee)  f = peak + (at_knee - peak) * (a - d->w) / (d->knee - d->w);
        else                   f = d->dz_far + (1.0f - d->dz_far) * a;
    } else {
        f = a <= d->w ? d->dz * a / d->w
                      : d->dz + (1.0f - d->dz) * (a - d->w) / (1.0f - d->w);
    }
    return u < 0.0f ? -f : f;
}

float ctl_deadzone_lipschitz(const ctl_deadzone_t *d)
{
    if (d->knee > d->w) {
        float at_knee = d->dz_far + (1.0f - d->dz_far) * d->knee;
        float peak = d->dz < at_knee ? d->dz : at_knee;
        float m = peak / d->w;
        float mid = (at_knee - peak) / (d->knee - d->w);
        float far = 1.0f - d->dz_far;
        if (mid > m) m = mid;
        return far > m ? far : m;
    }
    float a = d->dz / d->w;
    float b = (1.0f - d->dz) / (1.0f - d->w);
    return a > b ? a : b;
}

/* ----- state feedback ----------------------------------------------------- */

float ctl_sfb(const float *K, const float *x, const float *x_ref, int n)
{
    if (n < 0 || n > CTL_NMAX) return 0.0f;
    float s = 0.0f;
    for (int i = 0; i < n; i++) s += K[i] * (x[i] - x_ref[i]);
    return -s;
}

/* ----- discretisation ----------------------------------------------------- */

#define CTL_M (CTL_NMAX + 1)

static void mat_mul(int m, const float a[CTL_M][CTL_M], const float b[CTL_M][CTL_M],
                    float out[CTL_M][CTL_M])
{
    for (int i = 0; i < m; i++)
        for (int j = 0; j < m; j++) {
            float s = 0.0f;
            for (int k = 0; k < m; k++) s += a[i][k] * b[k][j];
            out[i][j] = s;
        }
}

int ctl_c2d(const float *Ac, const float *Bc, int n, float dt, float *Ad, float *Bd)
{
    if (n < 1 || n > CTL_NMAX || !Ac || !Bc || !Ad || !Bd) return -EINVAL;
    int m = n + 1;
    float M[CTL_M][CTL_M] = {{0}};
    float norm = 0.0f;
    for (int i = 0; i < n; i++) {
        float row = 0.0f;
        for (int j = 0; j < n; j++) {
            M[i][j] = Ac[i * n + j] * dt;
            row += fabsf(M[i][j]);
        }
        M[i][n] = Bc[i] * dt;
        row += fabsf(M[i][n]);
        if (row > norm) norm = row;
    }
    int squarings = 0;
    while (norm > 0.5f && squarings < 20) { norm *= 0.5f; squarings++; }
    float scale = 1.0f;
    for (int i = 0; i < squarings; i++) scale *= 0.5f;
    for (int i = 0; i < m; i++)
        for (int j = 0; j < m; j++) M[i][j] *= scale;

    float E[CTL_M][CTL_M] = {{0}}, T[CTL_M][CTL_M] = {{0}}, N[CTL_M][CTL_M];
    for (int i = 0; i < m; i++) { E[i][i] = 1.0f; T[i][i] = 1.0f; }
    for (int term = 1; term <= 12; term++) {
        mat_mul(m, T, M, N);
        float inv = 1.0f / (float)term;
        for (int i = 0; i < m; i++)
            for (int j = 0; j < m; j++) {
                T[i][j] = N[i][j] * inv;
                E[i][j] += T[i][j];
            }
    }
    for (int s = 0; s < squarings; s++) {
        mat_mul(m, E, E, N);
        for (int i = 0; i < m; i++)
            for (int j = 0; j < m; j++) E[i][j] = N[i][j];
    }
    for (int i = 0; i < n; i++) {
        for (int j = 0; j < n; j++) Ad[i * n + j] = E[i][j];
        Bd[i] = E[i][n];
    }
    return 0;
}

/* ----- LQR ---------------------------------------------------------------- */

int ctl_lqr_dare(const float *A, const float *B, const float *Q, float R, int n,
                 float *K, int max_iter, float tol, int *iters)
{
    if (n < 1 || n > CTL_NMAX || !A || !B || !Q || !K || !(R > 0.0f) || max_iter < 1)
        return -EINVAL;

    float P[CTL_NMAX][CTL_NMAX], PA[CTL_NMAX][CTL_NMAX], PB[CTL_NMAX];
    float Kn[CTL_NMAX], Pn[CTL_NMAX][CTL_NMAX];
    for (int i = 0; i < n; i++) {
        K[i] = 0.0f;
        for (int j = 0; j < n; j++) P[i][j] = Q[i * n + j];
    }

    for (int it = 1; it <= max_iter; it++) {
        float s = R;
        for (int i = 0; i < n; i++) {
            float v = 0.0f;
            for (int j = 0; j < n; j++) v += P[i][j] * B[j];
            PB[i] = v;
            s += B[i] * v;
        }
        for (int i = 0; i < n; i++)
            for (int j = 0; j < n; j++) {
                float v = 0.0f;
                for (int k = 0; k < n; k++) v += P[i][k] * A[k * n + j];
                PA[i][j] = v;
            }
        /* K = (R + B'PB)^-1 B'PA, and B'P = (PB)' because P is symmetric. */
        float kmove = 0.0f, kmag = 0.0f;
        for (int j = 0; j < n; j++) {
            float v = 0.0f;
            for (int i = 0; i < n; i++) v += B[i] * PA[i][j];
            Kn[j] = v / s;
            float d = fabsf(Kn[j] - K[j]);
            if (d > kmove) kmove = d;
            if (fabsf(Kn[j]) > kmag) kmag = fabsf(Kn[j]);
        }
        /* P+ = Q + A'PA - A'PB K */
        for (int i = 0; i < n; i++)
            for (int j = 0; j < n; j++) {
                float apa = 0.0f, apb = 0.0f;
                for (int k = 0; k < n; k++) {
                    apa += A[k * n + i] * PA[k][j];
                    apb += A[k * n + i] * PB[k];
                }
                Pn[i][j] = Q[i * n + j] + apa - apb * Kn[j];
            }
        for (int i = 0; i < n; i++)
            for (int j = 0; j < n; j++) P[i][j] = 0.5f * (Pn[i][j] + Pn[j][i]);
        for (int j = 0; j < n; j++) K[j] = Kn[j];

        if (it > 1 && kmove <= tol * (kmag + 1e-6f)) {
            if (iters) *iters = it;
            return 0;
        }
    }
    if (iters) *iters = max_iter;
    return -EDOM;
}
