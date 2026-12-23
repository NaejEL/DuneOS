#include "bala_model.h"

#include <stddef.h>

#include "duneos/control.h"

#define GRAVITY 9.80665f

bala_model_t bala_model_default(void)
{
    bala_model_t m = {
        .m_body = 0.30f, .l_com = 0.06f, .i_body = 0.00048f,
        .m_wheels = 0.06f, .i_wheels = 0.0020f, .i_rotor = 0.0f, .r_wheel = 0.0325f,
        .t_stall = 0.20f, .w_noload = 20.0f, .counts_rev = 2000.0f,
        .dz = 0.12f, .dz_w = 0.0164f,
        .track = 0.17f, .yaw_tau = 0.06f,
    };
    return m;
}

/* Weights tuned in test_bala_sim (S1 position, S3 recovery); the final values sit
 * next to the gains they produced in bala_gains.h. */
bala_weights_t bala_weights_default(void)
{
    bala_weights_t w = { .q_p = 32.3f, .q_v = 2.65f, .q_th = 584.0f, .q_w = 2.23f, .r = 118.0f };
    return w;
}

float bala_model_vmax(const bala_model_t *m)
{
    return m->w_noload * m->r_wheel;
}

float bala_model_yaw_gain(const bala_model_t *m)
{
    return 2.0f * m->r_wheel / m->track * m->w_noload;
}

void bala_model_linear(const bala_model_t *m, float Ac[16], float Bc[4])
{
    float r = m->r_wheel;
    float a = m->m_wheels + m->i_wheels / (r * r) + m->m_body;
    float b = m->m_body * m->l_com;
    float c = m->m_body * m->l_com * m->l_com + m->i_body;
    /* the gravity term keeps b; the mass matrix takes the rotor (docs/dev/bala-model.md) */
    float ap = a + m->i_rotor / (r * r);
    float bp = b - m->i_rotor / r;
    float cp = c + m->i_rotor;
    float d = ap * cp - bp * bp;
    float ts = m->t_stall;
    float kb = ts / m->w_noload;
    float ku = cp / r + bp;
    float kw = ap + bp / r;

    for (int i = 0; i < 16; i++) Ac[i] = 0.0f;
    Ac[0 * 4 + 1] = 1.0f;
    Ac[2 * 4 + 3] = 1.0f;
    /* tau = ts * u - kb * (v / r - omega) */
    Ac[1 * 4 + 1] = -ku * kb / (r * d);
    Ac[1 * 4 + 2] = -bp * b * GRAVITY / d;
    Ac[1 * 4 + 3] = ku * kb / d;
    Ac[3 * 4 + 1] = kw * kb / (r * d);
    Ac[3 * 4 + 2] = ap * b * GRAVITY / d;
    Ac[3 * 4 + 3] = -kw * kb / d;
    Bc[0] = 0.0f;
    Bc[1] = ku * ts / d;
    Bc[2] = 0.0f;
    Bc[3] = -kw * ts / d;
}

int bala_model_gains(const bala_model_t *m, const bala_weights_t *w, float dt, float K[BALA_NX])
{
    float Ac[16], Bc[4], Ad[16], Bd[4];
    bala_model_linear(m, Ac, Bc);
    int rc = ctl_c2d(Ac, Bc, 4, dt, Ad, Bd);
    if (rc < 0) return rc;

    float A[BALA_NX * BALA_NX] = { 0 }, B[BALA_NX] = { 0 }, Q[BALA_NX * BALA_NX] = { 0 };
    for (int i = 0; i < 4; i++) {
        for (int j = 0; j < 4; j++) A[i * BALA_NX + j] = Ad[i * 4 + j];
        A[i * BALA_NX + 4] = Bd[i];
    }
    B[4] = 1.0f;
    Q[0 * BALA_NX + 0] = w->q_p;
    Q[1 * BALA_NX + 1] = w->q_v;
    Q[2 * BALA_NX + 2] = w->q_th;
    Q[3 * BALA_NX + 3] = w->q_w;
    return ctl_lqr_dare(A, B, Q, w->r, BALA_NX, K, 40000, 1e-6f, NULL);
}
