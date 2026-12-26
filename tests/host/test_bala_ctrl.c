/*
 * test_bala_ctrl.c — the frame mapping (AC12), the safety state machine (AC13), the
 * headroom and trim rules (AC16), the filter-free tilt paths and the intent map of the
 * balancing app (apps/user/bala/bala_*.c), from the shipped sources.
 */
#include "bala_ctrl.h"
#include "bala_keys.h"
#include "duneos/input_ioctl.h"
#include "tassert.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define DT     0.01f
#define DEG    BALA_DEG
#define G_MS2  9.80665f

typedef struct {
    bala_ctrl_t     c;
    bala_ctrl_in_t  in;
    bala_ctrl_out_t out;
    int             steps;
} rig_t;

static void rig_init(rig_t *r, bala_est_kind_t kind)
{
    memset(r, 0, sizeof(*r));
    bala_ctrl_cfg_t cfg = bala_ctrl_cfg_default();
    cfg.est_kind = kind;
    bala_ctrl_init(&r->c, &cfg);
    r->in.imu.acc_norm = 1.0f;
    r->in.dt = DT;
    r->in.i2c_ok = true;
    r->in.calibrated = true;
    r->in.motors_enabled = true;
}

static void rig_step(rig_t *r)
{
    bala_ctrl_step(&r->c, &r->in, &r->out);
    r->steps++;
}

static void rig_run(rig_t *r, float seconds)
{
    int n = (int)(seconds / DT + 0.5f);
    for (int i = 0; i < n; i++) rig_step(r);
}

static int rig_arm(rig_t *r)
{
    int n = 0;
    while (r->c.mode != BALA_RUN && n < 400) { rig_step(r); n++; }
    return n;
}

static bool out_is_zero(const bala_ctrl_out_t *o)
{
    return o->u_l == 0.0f && o->u_r == 0.0f && o->c_l == 0.0f && o->c_r == 0.0f && o->m0 == 0 && o->m1 == 0;
}

static void lean_to(rig_t *r, float deg, float seconds)
{
    int n = (int)(seconds / DT + 0.5f);
    float step = (deg * DEG - r->in.imu.lean) / (float)n;
    for (int i = 0; i < n; i++) {
        r->in.imu.lean += step;
        r->in.imu.lean_rate = step / DT;
        rig_step(r);
    }
    r->in.imu.lean_rate = 0.0f;
}

/* AC12 ---------------------------------------------------------------------- */

static void test_frame_lean_from_accelerometer(void)
{
    bala_frame_t f = bala_frame_default();
    float g[3] = { 0 };
    bala_frame_out_t o;
    float fwd_down[3] = { 0.0f, -0.26f * G_MS2, 0.966f * G_MS2 };
    bala_frame_imu(&f, fwd_down, g, &o);
    CHECK(fabsf(o.lean / DEG - 15.0f) < 0.5f);
    float back_down[3] = { 0.0f, 0.26f * G_MS2, 0.966f * G_MS2 };
    bala_frame_imu(&f, back_down, g, &o);
    CHECK(fabsf(o.lean / DEG + 15.0f) < 0.5f);
    CHECK(fabsf(o.acc_norm - 1.0f) < 0.01f);
}

static void test_frame_gyro_and_yaw(void)
{
    bala_frame_t f = bala_frame_default();
    float a[3] = { 0.0f, 0.0f, G_MS2 };
    bala_frame_out_t o;
    float gx[3] = { 0.5f, 0.0f, 0.0f };
    bala_frame_imu(&f, a, gx, &o);
    CHECK(o.lean_rate < 0.0f);
    f.gyro_sign = -1;
    bala_frame_imu(&f, a, gx, &o);
    CHECK(o.lean_rate > 0.0f);

    f = bala_frame_default();
    float cw[3] = { 0.0f, 0.0f, -0.7f };
    bala_frame_imu(&f, a, cw, &o);
    CHECK(o.turn_rate > 0.0f);
    f.yaw_sign = -1;
    bala_frame_imu(&f, a, cw, &o);
    CHECK(o.turn_rate < 0.0f);
}

static void test_frame_motors_and_counts(void)
{
    bala_frame_t f = bala_frame_default();
    int l, r, m0, m1;
    bala_frame_counts(&f, -40, 40, &l, &r);
    CHECK_INT(l, 40);
    CHECK_INT(r, 40);
    bala_frame_motors(&f, 60.0f / 255.0f, 60.0f / 255.0f, &m0, &m1);
    CHECK_INT(m0, 60);
    CHECK_INT(m1, 60);
    f.motor_sign = -1;
    bala_frame_counts(&f, -40, 40, &l, &r);
    CHECK_INT(l, -40);
    CHECK_INT(r, -40);
    bala_frame_motors(&f, 60.0f / 255.0f, 60.0f / 255.0f, &m0, &m1);
    CHECK_INT(m0, -60);
    CHECK_INT(m1, -60);
}

static void test_frame_swap_and_axes(void)
{
    bala_frame_t f = bala_frame_default();
    f.swap = 1;
    int m0, m1, l, r;
    bala_frame_motors(&f, 0.5f, -0.5f, &m0, &m1);
    CHECK(m0 < 0 && m1 > 0);
    bala_frame_counts(&f, -10, 20, &l, &r);
    CHECK_INT(l, 20);
    CHECK_INT(r, 10);
    CHECK(bala_frame_valid(&f));
    f.up = f.fwd;
    CHECK(!bala_frame_valid(&f));
    int8_t a;
    CHECK(bala_frame_parse_axis("-z", &a) && a == -3);
    CHECK(!bala_frame_parse_axis("w", &a));
    /* Heap copies of exactly the string and its terminator: a read past it is out of bounds. */
    static const char *const bad[] = { "", "+", "-", "xx", "+xy", "-" };
    for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        size_t n = strlen(bad[i]) + 1;
        char *exact = malloc(n);
        CHECK(exact != NULL);
        memcpy(exact, bad[i], n);
        a = 7;
        CHECK(!bala_frame_parse_axis(exact, &a));
        CHECK(a == 7);
        free(exact);
    }
    CHECK(bala_frame_parse_axis("+x", &a) && a == 1);
    CHECK_STR(bala_frame_axis_name(2), "y");
}

/* AC13 ---------------------------------------------------------------------- */

static void test_a_motors_disabled_never_drives(void)
{
    rig_t r;
    rig_init(&r, BALA_EST_COMP);
    r.in.motors_enabled = false;
    for (int i = 0; i < 600; i++) {
        r.in.imu.lean = (float)((i % 90) - 45) * DEG;
        r.in.imu.lean_rate = (float)(i % 7) * 0.3f;
        r.in.left_counts = i % 11;
        r.in.right_counts = -(i % 5);
        r.in.speed = 1.0f;
        r.in.turn = -1.0f;
        rig_step(&r);
        CHECK(out_is_zero(&r.out));
    }
    CHECK(r.c.mode != BALA_RUN && r.c.mode != BALA_ARMING);
}

static void test_b_arming_needs_a_calm_second(void)
{
    rig_t r;
    rig_init(&r, BALA_EST_COMP);
    int n0 = rig_arm(&r);
    CHECK(n0 >= 100 && n0 <= 104);

    rig_init(&r, BALA_EST_COMP);
    for (int i = 0; i < 99; i++) rig_step(&r);
    CHECK_INT(r.c.mode, BALA_ARMING);
}

static void test_b_every_violation_restarts_the_window(void)
{
    rig_t base;
    rig_init(&base, BALA_EST_COMP);
    int n0 = rig_arm(&base);

    for (int kind = 0; kind < 4; kind++) {
        rig_t r;
        rig_init(&r, BALA_EST_COMP);
        for (int i = 0; i < 50; i++) rig_step(&r);
        CHECK_INT(r.c.mode, BALA_ARMING);
        if (kind == 0) {
            lean_to(&r, 4.0f, DT);
            lean_to(&r, 0.0f, DT);
        } else if (kind == 1) {
            r.in.imu.lean_rate = 12.0f * DEG;
            rig_step(&r);
            r.in.imu.lean_rate = 0.0f;
        } else if (kind == 2) {
            r.in.left_counts = r.in.right_counts = 60;
            rig_step(&r);
            r.in.left_counts = r.in.right_counts = 0;
        } else {
            r.in.motors_enabled = false;
            rig_step(&r);
            r.in.motors_enabled = true;
        }
        CHECK(r.c.mode != BALA_RUN);
        int n = rig_arm(&r);
        CHECK(n >= n0 - 50 + 40);
        CHECK_INT(r.c.mode, BALA_RUN);
    }
}

/* dz_factor 0 is no lift at all: the command equals the controller's output, small or large; the default lifts it. */
static void test_dz_factor_zero_adds_no_lift(void)
{
    for (int zero = 0; zero < 2; zero++) {
        rig_t r;
        memset(&r, 0, sizeof(r));
        bala_ctrl_cfg_t cfg = bala_ctrl_cfg_default();
        if (zero) cfg.dz_factor = 0.0f;
        bala_ctrl_init(&r.c, &cfg);
        r.in.imu.acc_norm = 1.0f;
        r.in.dt = DT;
        r.in.i2c_ok = true;
        r.in.calibrated = true;
        r.in.motors_enabled = true;
        r.in.imu.lean = 1.5f * DEG;
        rig_arm(&r);
        float worst = 0.0f, biggest_u = 0.0f;
        for (int i = 0; i < 200; i++) {
            r.in.imu.lean = (1.5f + 0.02f * (float)i) * DEG;
            rig_step(&r);
            float d = fabsf(r.out.c_l - r.out.u_l);
            if (d > worst) worst = d;
            if (fabsf(r.out.u_l) > biggest_u) biggest_u = fabsf(r.out.u_l);
        }
        CHECK(biggest_u > 0.1f);
        if (zero) CHECK(worst == 0.0f);
        else CHECK(worst > 0.01f);
    }
}

static void test_c_output_ramps_from_zero(void)
{
    rig_t r;
    rig_init(&r, BALA_EST_COMP);
    r.in.imu.lean = 1.5f * DEG;
    rig_arm(&r);
    float u[120];
    for (int i = 0; i < 120; i++) {
        rig_step(&r);
        u[i] = fabsf(r.out.u_l);
    }
    float final = u[119];
    CHECK(final > 0.05f);
    CHECK(u[0] < 0.2f * final);
    CHECK(u[11] < 0.65f * final);          /* the ramp's own shape is 0.632 at step 11; the dead-zone lift pulled it to 0.585 when the outputs were small */
    for (int i = 1; i < 24; i++) CHECK(u[i] >= u[i - 1]);
    for (int i = 0; i < 120; i++) CHECK(u[i] <= 1.05f * final);
}

static void test_d_fall_stops_and_rearming_needs_the_window(void)
{
    rig_t r;
    rig_init(&r, BALA_EST_COMP);
    rig_arm(&r);
    rig_run(&r, 0.5f);
    lean_to(&r, 41.0f, 0.5f);
    rig_step(&r);
    CHECK_INT(r.c.mode, BALA_FALLEN);
    CHECK(out_is_zero(&r.out));
    rig_run(&r, 1.0f);
    CHECK_INT(r.c.mode, BALA_FALLEN);
    lean_to(&r, 0.0f, 0.5f);
    rig_run(&r, 0.2f);
    CHECK(r.c.mode == BALA_IDLE || r.c.mode == BALA_ARMING);
    CHECK(out_is_zero(&r.out));
    CHECK(r.c.mode != BALA_RUN);
    int n = rig_arm(&r);
    CHECK(n >= 30 && n < 100);
}

/* The same recovery for every fault: a fall that zeroes the output in the step it happens, and a
 * robot that arms again once it is upright and calm for arm_s. */
static void expect_rearms(rig_t *r)
{
    CHECK_INT(r->c.mode, BALA_FALLEN);
    CHECK(out_is_zero(&r->out));
    CHECK(r->out.computed);
    r->in.dt = DT;
    r->in.i2c_ok = true;
    r->in.imu.lean = 0.0f;
    r->in.imu.lean_rate = 0.0f;
    for (int i = 0; i < 300 && r->c.mode == BALA_FALLEN; i++) rig_step(r);
    CHECK(r->c.mode == BALA_IDLE || r->c.mode == BALA_ARMING);
    CHECK(out_is_zero(&r->out));
    int n = rig_arm(r);
    CHECK(n >= 90 && n <= 250);
    CHECK_INT(r->c.mode, BALA_RUN);
    CHECK_INT(r->c.fault, BALA_FAULT_NONE);
}

static void test_e_every_fault_is_a_fall_cleared_by_standing_up(void)
{
    for (int kind = 0; kind < 2; kind++) {
        rig_t r;
        rig_init(&r, BALA_EST_COMP);
        rig_arm(&r);
        rig_run(&r, 0.3f);
        r.in.dt = kind == 0 ? 0.0f : 10.5f * DT;
        rig_step(&r);
        CHECK_INT(r.c.fault, BALA_FAULT_DT);
        expect_rearms(&r);
    }
    rig_t r;
    rig_init(&r, BALA_EST_COMP);
    rig_arm(&r);
    r.in.dt = 9.5f * DT;
    rig_step(&r);
    CHECK_INT(r.c.mode, BALA_RUN);
    r.in.dt = -DT;
    rig_step(&r);
    CHECK_INT(r.c.fault, BALA_FAULT_DT);
    expect_rearms(&r);

    rig_init(&r, BALA_EST_COMP);
    rig_arm(&r);
    rig_run(&r, 0.3f);
    r.in.i2c_ok = false;
    for (int i = 0; i < 10; i++) rig_step(&r);
    CHECK_INT(r.c.fault, BALA_FAULT_I2C);
    expect_rearms(&r);

    rig_init(&r, BALA_EST_COMP);
    rig_arm(&r);
    rig_run(&r, 0.3f);
    r.in.write_dead = true;
    rig_step(&r);
    CHECK_INT(r.c.fault, BALA_FAULT_I2C);
    r.in.write_dead = false;
    expect_rearms(&r);

    rig_init(&r, BALA_EST_COMP);
    rig_arm(&r);
    rig_run(&r, 0.3f);
    for (int i = 0; i < 400 && r.c.fault != BALA_FAULT_RUNAWAY; i++) {
        float target = i < 30 ? (float)(i + 1) : 30.0f;
        r.in.imu.lean_rate = (target * DEG - r.in.imu.lean) / DT;
        r.in.imu.lean = target * DEG;
        rig_step(&r);
    }
    CHECK_INT(r.c.fault, BALA_FAULT_RUNAWAY);
    expect_rearms(&r);
}

static void test_a_fault_threshold_is_the_configs(void)
{
    rig_t r;
    memset(&r, 0, sizeof(r));
    bala_ctrl_cfg_t cfg = bala_ctrl_cfg_default();
    cfg.i2c_fail_max = 6;
    cfg.dt_max_periods = 5.0f;
    bala_ctrl_init(&r.c, &cfg);
    r.in.imu.acc_norm = 1.0f;
    r.in.dt = DT;
    r.in.i2c_ok = true;
    r.in.calibrated = true;
    r.in.motors_enabled = true;
    rig_arm(&r);
    r.in.dt = 4.0f * DT;
    rig_step(&r);
    CHECK_INT(r.c.mode, BALA_RUN);
    r.in.dt = 5.5f * DT;
    rig_step(&r);
    CHECK_INT(r.c.fault, BALA_FAULT_DT);

    rig_arm(&r);
    CHECK(r.c.mode != BALA_RUN);
    r.in.dt = DT;
    expect_rearms(&r);
    r.in.i2c_ok = false;
    for (int i = 0; i < 5; i++) rig_step(&r);
    CHECK_INT(r.c.mode, BALA_RUN);
    rig_step(&r);
    CHECK_INT(r.c.fault, BALA_FAULT_I2C);
}

/* The command is held for 20 ms, gone by 60 ms, and the bus is given up at i2c_fail_max. */
static void test_f_a_gap_fades_the_command_and_a_dead_bus_cuts_it(void)
{
    rig_t r;
    rig_init(&r, BALA_EST_COMP);
    rig_arm(&r);
    lean_to(&r, 8.0f, 0.4f);
    CHECK_INT(r.c.mode, BALA_RUN);
    bala_ctrl_out_t last = r.out;
    CHECK(fabsf(last.c_l) > 0.3f);
    r.in.i2c_ok = false;
    static const float left[] = { 1.0f, 1.0f, 0.75f, 0.5f, 0.25f, 0.0f, 0.0f, 0.0f, 0.0f };
    for (unsigned i = 0; i < 9; i++) {
        rig_step(&r);
        CHECK_INT(r.c.mode, BALA_RUN);
        CHECK(r.out.computed);
        CHECK(fabsf(r.out.c_l - left[i] * last.c_l) < 0.01f);
        CHECK(fabsf(r.out.c_r - left[i] * last.c_r) < 0.01f);
        CHECK(fabsf(r.c.u_prev - r.out.u_l) < 0.01f);
    }
    CHECK(r.out.m0 == 0 && r.out.m1 == 0);
    rig_step(&r);
    CHECK_INT(r.c.mode, BALA_FALLEN);
    CHECK_INT(r.c.fault, BALA_FAULT_I2C);
    CHECK(r.out.computed && out_is_zero(&r.out));

    /* One blocked read that lasted 50 ms: the command is nearly gone at once. */
    rig_init(&r, BALA_EST_COMP);
    rig_arm(&r);
    lean_to(&r, 8.0f, 0.4f);
    last = r.out;
    r.in.i2c_ok = false;
    r.in.dt = 0.05f;
    rig_step(&r);
    CHECK(fabsf(r.out.c_l) < 0.26f * fabsf(last.c_l));

    /* Switched off by hand in the middle of a gap: zero at once. */
    r.in.motors_enabled = false;
    rig_step(&r);
    CHECK(r.out.computed && out_is_zero(&r.out));
    CHECK(r.c.mode != BALA_RUN);
}

/* A robot that turns at a steady rate and rolls at a steady speed is found again where it is after a gap. */
static void test_f_the_estimate_covers_the_missed_periods(void)
{
    rig_t a, b;
    rig_t *const rigs[2] = { &a, &b };
    for (int k = 0; k < 2; k++) {
        rig_t *r = rigs[k];
        rig_init(r, BALA_EST_COMP);
        rig_arm(r);
        r->in.imu.acc_norm = 2.0f;          /* the gyro alone */
        r->in.imu.lean_rate = 0.5f;
        r->in.left_counts = r->in.right_counts = 5;
        rig_run(r, 0.1f);
    }
    a.in.i2c_ok = false;
    for (int i = 0; i < 3; i++) rig_step(&a);
    a.in.i2c_ok = true;
    a.in.left_counts = a.in.right_counts = 20;
    rig_step(&a);
    for (int i = 0; i < 4; i++) rig_step(&b);
    CHECK(fabsf(a.c.est.lean - b.c.est.lean) < 1e-4f);
    CHECK(fabsf(a.c.est.x - b.c.est.x) < 1e-5f);
    CHECK(fabsf(a.c.est.v - b.c.est.v) < 0.005f);
}

static void test_f_after_a_long_gap_the_lean_comes_from_the_accelerometer(void)
{
    rig_t r;
    rig_init(&r, BALA_EST_COMP);
    r.in.motors_enabled = false;
    rig_run(&r, 0.5f);
    r.in.i2c_ok = false;
    rig_run(&r, 3.0f);
    r.in.i2c_ok = true;
    r.in.imu.lean = 0.3f;
    r.in.imu.lean_rate = 2.0f;
    rig_step(&r);
    CHECK(fabsf(r.c.est.lean - 0.3f) < 0.03f);
}

/* Periods from the start of a runaway to the cut; the wheels turn at `counts` a period, the lean swings by `swing` degrees. */
static int runaway_after(int counts, float swing)
{
    rig_t r;
    rig_init(&r, BALA_EST_COMP);
    rig_arm(&r);
    rig_run(&r, 0.3f);
    lean_to(&r, 20.0f, 0.1f);
    r.in.left_counts = r.in.right_counts = counts;
    rig_run(&r, 0.1f);
    int from = r.steps;
    for (int i = 0; i < 400 && r.c.mode == BALA_RUN; i++) {
        float target = (20.0f + 0.5f * swing * sinf(0.2f * (float)i)) * DEG;
        r.in.imu.lean_rate = (target - r.in.imu.lean) / DT;
        r.in.imu.lean = target;
        rig_step(&r);
    }
    CHECK_INT(r.c.fault, BALA_FAULT_RUNAWAY);
    CHECK(out_is_zero(&r.out));
    return r.steps - from;
}

/* Wheels at the ceiling and a lean that does not answer: off the ground, cut in half a second. Anything else that
 * saturates is a robot being pushed or held: two seconds. */
static void test_g_a_lifted_robot_is_cut_in_half_a_second_a_pushed_one_in_two(void)
{
    int lifted = runaway_after(57, 1.0f), swung = runaway_after(57, 10.0f), held = runaway_after(20, 0.0f);
    CHECK(lifted >= 35 && lifted <= 55);
    CHECK(swung >= 170 && swung <= 205);
    CHECK(held >= 170 && held <= 205);
}

/* The place it holds: kept through a short wander, given up when it is carried off, kept again where it is let go. */
static void test_the_place_it_holds_follows_a_robot_that_is_carried_off(void)
{
    rig_t r;
    rig_init(&r, BALA_EST_COMP);
    rig_arm(&r);
    rig_run(&r, 0.3f);
    float from = r.c.p_ref;
    r.in.left_counts = r.in.right_counts = 8;            /* 40 mm/s for a second */
    rig_run(&r, 1.0f);
    CHECK(fabsf(r.c.p_ref - from) < 1e-6f);
    r.in.left_counts = r.in.right_counts = 20;           /* 100 mm/s */
    rig_run(&r, 1.5f);
    CHECK(fabsf(r.c.est.x - r.c.p_ref - 0.08f) < 0.001f);
    float held = r.c.p_ref;
    r.in.left_counts = r.in.right_counts = -10;
    rig_run(&r, 0.8f);
    CHECK(fabsf(r.c.p_ref - held) < 1e-6f);
}

static void test_g_a_short_saturation_is_survived(void)
{
    rig_t r;
    rig_init(&r, BALA_EST_COMP);
    rig_arm(&r);
    rig_run(&r, 0.3f);
    lean_to(&r, 30.0f, 0.1f);
    rig_run(&r, 0.2f);
    lean_to(&r, 0.0f, 0.2f);
    rig_run(&r, 1.0f);
    CHECK_INT(r.c.mode, BALA_RUN);
}

static void test_h_disabling_zeroes_in_the_same_step(void)
{
    rig_t r;
    rig_init(&r, BALA_EST_COMP);
    r.in.imu.lean = 2.5f * DEG;
    rig_arm(&r);
    rig_run(&r, 0.5f);
    CHECK(!out_is_zero(&r.out));
    r.in.motors_enabled = false;
    rig_step(&r);
    CHECK(out_is_zero(&r.out));
    CHECK_INT(r.c.mode, BALA_IDLE);

    rig_init(&r, BALA_EST_COMP);
    for (int i = 0; i < 50; i++) rig_step(&r);
    CHECK_INT(r.c.mode, BALA_ARMING);
    r.in.motors_enabled = false;
    rig_step(&r);
    CHECK(out_is_zero(&r.out));
    CHECK_INT(r.c.mode, BALA_IDLE);
}

static void test_calibration_gates_the_start(void)
{
    rig_t r;
    rig_init(&r, BALA_EST_COMP);
    r.in.calibrated = false;
    rig_run(&r, 3.0f);
    CHECK_INT(r.c.mode, BALA_CALIB);
    CHECK(out_is_zero(&r.out));
    r.in.calibrated = true;
    CHECK(rig_arm(&r) > 90);
}

/* AC16 ---------------------------------------------------------------------- */

static void test_headroom_never_clips_the_balance_term(void)
{
    int checked = 0;
    rig_t r;
    rig_init(&r, BALA_EST_COMP);
    rig_arm(&r);
    rig_run(&r, 0.5f);
    r.in.turn = 1.0f;
    for (int i = 0; i < 300 && r.c.mode == BALA_RUN; i++) {
        lean_to(&r, 0.08f * (float)i, DT);
        float ub = fabsf(r.c.out_bal), w = fabsf(r.c.out_yaw);
        CHECK(ub + w <= 1.0f + 1e-5f);
        CHECK(fabsf(r.out.u_l) <= 1.0f + 1e-5f && fabsf(r.out.u_r) <= 1.0f + 1e-5f);
        if (ub > 0.85f && ub < 0.95f) {
            CHECK(w <= 1.0f - ub + 1e-5f);
            checked++;
        }
    }
    CHECK(checked > 0);
}

static void test_integrators_hold_while_saturated(void)
{
    rig_t r;
    rig_init(&r, BALA_EST_COMP);
    rig_arm(&r);
    rig_run(&r, 0.5f);
    r.in.turn = 1.0f;
    lean_to(&r, 30.0f, 0.2f);
    float learned = r.c.trim_learned, integ = r.c.yaw_pi.integ;
    CHECK(r.out.saturated);
    for (int i = 0; i < 15; i++) {
        rig_step(&r);
        CHECK(r.out.saturated);
        CHECK(r.c.yaw_pi.integ == integ);
        CHECK(r.c.trim_learned == learned);
    }
}

static void feed_drift(rig_t *r, float metres)
{
    r->c.p_ref = r->c.est.x - metres;
}

static void test_learned_trim_rate_and_clamp(void)
{
    rig_t r;
    rig_init(&r, BALA_EST_COMP);
    rig_arm(&r);
    rig_run(&r, 0.5f);
    float t0 = bala_ctrl_trim_learned_deg(&r.c);
    feed_drift(&r, -0.05f);
    for (int i = 0; i < 100; i++) {
        rig_step(&r);
        if (i % 10 == 0) feed_drift(&r, -0.05f);
    }
    float d = bala_ctrl_trim_learned_deg(&r.c) - t0;
    CHECK(fabsf(d) > 0.05f);
    CHECK(fabsf(d) <= 0.2f * 1.0f + 0.011f);

    r.c.trim_learned = 9.95f * DEG;
    for (int i = 0; i < 300; i++) {
        feed_drift(&r, -0.05f);
        rig_step(&r);
    }
    CHECK(bala_ctrl_trim_learned_deg(&r.c) <= 10.0f + 1e-3f);
}

static void test_learned_trim_frozen_when_driven(void)
{
    rig_t r;
    rig_init(&r, BALA_EST_COMP);
    rig_arm(&r);
    rig_run(&r, 0.5f);

    float t0 = r.c.trim_learned;
    r.in.speed = 0.5f;
    for (int i = 0; i < 50; i++) {
        feed_drift(&r, -0.05f);
        rig_step(&r);
    }
    CHECK(r.c.trim_learned == t0);
    r.in.speed = 0.0f;

    rig_init(&r, BALA_EST_COMP);
    rig_arm(&r);
    rig_run(&r, 0.5f);
    lean_to(&r, 6.0f, 0.2f);
    t0 = r.c.trim_learned;
    for (int i = 0; i < 30; i++) {
        feed_drift(&r, -0.05f);
        rig_step(&r);
        if (fabsf(r.c.est.lean) <= 5.0f * DEG) break;
    }
    CHECK(r.c.trim_learned == t0);

    rig_init(&r, BALA_EST_COMP);
    rig_arm(&r);
    rig_run(&r, 0.5f);
    CHECK_INT(bala_ctrl_trick(&r.c, BALA_TRICK_STEP_FWD), BALA_TRICK_OK);
    t0 = r.c.trim_learned;
    for (int i = 0; i < 20; i++) {
        feed_drift(&r, -0.05f);
        rig_step(&r);
    }
    CHECK(r.c.trim_learned == t0);
}

static void test_learning_can_be_switched_off(void)
{
    rig_t r;
    rig_init(&r, BALA_EST_COMP);
    r.c.cfg.learn_trim = false;
    rig_arm(&r);
    rig_run(&r, 0.5f);
    for (int i = 0; i < 100; i++) {
        feed_drift(&r, -0.05f);
        rig_step(&r);
    }
    CHECK(r.c.trim_learned == 0.0f);
}

static void test_user_trim_steps_clamp_and_add(void)
{
    rig_t r;
    rig_init(&r, BALA_EST_COMP);
    bala_ctrl_trim_step(&r.c, 3);
    CHECK(fabsf(bala_ctrl_trim_user_deg(&r.c) - 0.3f) < 1e-4f);
    bala_ctrl_trim_step(&r.c, -5);
    CHECK(fabsf(bala_ctrl_trim_user_deg(&r.c) + 0.2f) < 1e-4f);
    bala_ctrl_trim_set_deg(&r.c, 55.0f);
    CHECK(fabsf(bala_ctrl_trim_user_deg(&r.c) - 10.0f) < 1e-4f);
    bala_ctrl_trim_set_deg(&r.c, -55.0f);
    CHECK(fabsf(bala_ctrl_trim_user_deg(&r.c) + 10.0f) < 1e-4f);
    bala_ctrl_trim_set_deg(&r.c, 1.0f);
    r.c.trim_learned = 2.0f * DEG;
    CHECK(fabsf(bala_ctrl_trim_deg(&r.c) - 3.0f) < 1e-4f);
}

/* Trick admission through the controller ---------------------------------------- */

static void test_tricks_need_run_and_calm(void)
{
    rig_t r;
    rig_init(&r, BALA_EST_COMP);
    CHECK_INT(bala_ctrl_trick(&r.c, BALA_TRICK_TURN_R90), BALA_TRICK_NOT_RUNNING);
    rig_arm(&r);
    rig_run(&r, 0.3f);
    CHECK_INT(bala_ctrl_trick(&r.c, BALA_TRICK_TURN_R90), BALA_TRICK_OK);
    CHECK_INT(bala_ctrl_trick(&r.c, BALA_TRICK_TURN_L90), BALA_TRICK_BUSY);
    bala_ctrl_trick_abort(&r.c);
    CHECK_INT(r.c.trick.id, BALA_TRICK_NONE);
    lean_to(&r, 8.0f, 0.2f);
    CHECK_INT(bala_ctrl_trick(&r.c, BALA_TRICK_TURN_R90), BALA_TRICK_NOT_UPRIGHT);
}

static void test_a_manual_command_aborts_a_trick(void)
{
    rig_t r;
    rig_init(&r, BALA_EST_COMP);
    rig_arm(&r);
    rig_run(&r, 0.3f);
    CHECK_INT(bala_ctrl_trick(&r.c, BALA_TRICK_SPIN_R360), BALA_TRICK_OK);
    rig_run(&r, 0.2f);
    r.in.turn = 0.5f;
    rig_step(&r);
    CHECK_INT(r.c.trick.id, BALA_TRICK_NONE);
}

static void test_a_fall_and_a_disable_abort_a_trick(void)
{
    rig_t r;
    rig_init(&r, BALA_EST_COMP);
    rig_arm(&r);
    rig_run(&r, 0.3f);
    CHECK_INT(bala_ctrl_trick(&r.c, BALA_TRICK_SPIN_R360), BALA_TRICK_OK);
    r.in.motors_enabled = false;
    rig_step(&r);
    CHECK_INT(r.c.trick.id, BALA_TRICK_NONE);

    rig_init(&r, BALA_EST_COMP);
    rig_arm(&r);
    rig_run(&r, 0.3f);
    CHECK_INT(bala_ctrl_trick(&r.c, BALA_TRICK_SPIN_R360), BALA_TRICK_OK);
    lean_to(&r, 41.0f, 0.5f);
    rig_step(&r);
    CHECK_INT(r.c.mode, BALA_FALLEN);
    CHECK_INT(r.c.trick.id, BALA_TRICK_NONE);
}

/* The tilt paths carry no software filter (Q17) ------------------------------------- */

static void sine_tracking(bala_est_kind_t kind, float *lean_err, float *rate_err)
{
    rig_t r;
    rig_init(&r, kind);
    r.in.motors_enabled = false;
    const float amp = 0.1f, w = 2.0f * 3.14159265f * 5.0f;
    float max_l = 0.0f, max_r = 0.0f;
    for (int i = 0; i < 600; i++) {
        float t = (float)i * DT;
        r.in.imu.lean = amp * sinf(w * t);
        r.in.imu.lean_rate = amp * w * cosf(w * t);
        rig_step(&r);
        if (i >= 300) {
            float el = fabsf(r.c.est.lean - r.in.imu.lean), er = fabsf(r.c.est.rate - r.in.imu.lean_rate);
            if (el > max_l) max_l = el;
            if (er > max_r) max_r = er;
        }
    }
    *lean_err = max_l / amp;
    *rate_err = max_r / (amp * w);
}

static void test_tilt_paths_are_identity_at_5hz(void)
{
    float el, er;
    sine_tracking(BALA_EST_COMP, &el, &er);
    CHECK(el < 0.2f);
    CHECK(er == 0.0f);
    sine_tracking(BALA_EST_KALMAN, &el, &er);
    CHECK(el < 0.2f);
    CHECK(er < 0.05f);
}

/* The intent map ---------------------------------------------------------------- */

static void test_keys_trim_only_while_balancing(void)
{
    CHECK_INT(bala_keys_map(BALA_SCREEN_MAIN, true, true, INPUT_INTENT_PREV), BALA_ACT_TRIM_DOWN);
    CHECK_INT(bala_keys_map(BALA_SCREEN_MAIN, true, true, INPUT_INTENT_NEXT), BALA_ACT_TRIM_UP);
    CHECK_INT(bala_keys_map(BALA_SCREEN_MAIN, false, false, INPUT_INTENT_PREV), BALA_ACT_NONE);
    CHECK_INT(bala_keys_map(BALA_SCREEN_MAIN, false, false, INPUT_INTENT_NEXT), BALA_ACT_CAPTURE);
    CHECK_INT(bala_keys_map(BALA_SCREEN_MAIN, false, true, INPUT_INTENT_NEXT), BALA_ACT_NONE);
    CHECK_INT(bala_keys_map(BALA_SCREEN_MENU, false, false, INPUT_INTENT_NEXT), BALA_ACT_MENU_NEXT);
}

static void test_keys_menu_navigation(void)
{
    CHECK_INT(bala_keys_map(BALA_SCREEN_MAIN, false, false, INPUT_INTENT_VALIDATE), BALA_ACT_OPEN_MENU);
    CHECK_INT(bala_keys_map(BALA_SCREEN_MAIN, false, false, INPUT_INTENT_MENU), BALA_ACT_OPEN_MENU);
    CHECK_INT(bala_keys_map(BALA_SCREEN_MENU, false, false, INPUT_INTENT_PREV), BALA_ACT_MENU_PREV);
    CHECK_INT(bala_keys_map(BALA_SCREEN_MENU, false, false, INPUT_INTENT_NEXT), BALA_ACT_MENU_NEXT);
    CHECK_INT(bala_keys_map(BALA_SCREEN_MENU, false, false, INPUT_INTENT_VALIDATE), BALA_ACT_MENU_SELECT);
    CHECK_INT(bala_keys_map(BALA_SCREEN_MENU, false, false, INPUT_INTENT_MENU), BALA_ACT_MENU_CLOSE);
    CHECK_INT(bala_keys_map(BALA_SCREEN_MENU, false, false, INPUT_INTENT_BACK), BALA_ACT_MENU_CLOSE);
}

/* The "Remote: on/off" menu item (BALA_M_REMOTE) is chosen like any other: the map hands the
 * selection to the menu in every state, balancing and motors on included, and the one thing
 * BACK does with the motors on is the stop, never a menu selection. */
static void test_keys_remote_menu_item_is_a_plain_selection(void)
{
    static const bool states[4][2] = { { false, false }, { true, false }, { true, true }, { false, true } };
    for (int i = 0; i < 4; i++) {
        CHECK_INT(bala_keys_map(BALA_SCREEN_MENU, states[i][0], states[i][1], INPUT_INTENT_VALIDATE),
                  BALA_ACT_MENU_SELECT);
        CHECK_INT(bala_keys_map(BALA_SCREEN_MENU, states[i][0], states[i][1], INPUT_INTENT_NEXT),
                  BALA_ACT_MENU_NEXT);
    }
}

static void test_keys_back_is_the_stop(void)
{
    static const bala_screen_t screens[] = { BALA_SCREEN_MAIN, BALA_SCREEN_MENU,
                                             BALA_SCREEN_CONFIRM_ENABLE };
    for (int i = 0; i < 3; i++) {
        CHECK_INT(bala_keys_map(screens[i], true, true, INPUT_INTENT_BACK), BALA_ACT_DISABLE_MOTORS);
        CHECK_INT(bala_keys_map(screens[i], false, true, INPUT_INTENT_BACK), BALA_ACT_DISABLE_MOTORS);
    }
    CHECK_INT(bala_keys_map(BALA_SCREEN_MAIN, false, false, INPUT_INTENT_BACK), BALA_ACT_EXIT);
    CHECK_INT(bala_keys_map(BALA_SCREEN_CONFIRM_ENABLE, false, false, INPUT_INTENT_BACK), BALA_ACT_CANCEL);
}

static void test_keys_confirm_needs_validate_and_nothing_else(void)
{
    static const uint8_t others[] = { INPUT_INTENT_NONE, INPUT_INTENT_PREV, INPUT_INTENT_NEXT,
                                      INPUT_INTENT_ALT_PREV, INPUT_INTENT_ALT_NEXT, INPUT_INTENT_TEXT,
                                      INPUT_INTENT_ERASE, INPUT_INTENT_MENU };
    for (unsigned i = 0; i < sizeof(others); i++) {
        CHECK_INT(bala_keys_map(BALA_SCREEN_CONFIRM_ENABLE, false, false, others[i]), BALA_ACT_NONE);
    }
    CHECK_INT(bala_keys_map(BALA_SCREEN_CONFIRM_ENABLE, false, false, INPUT_INTENT_VALIDATE), BALA_ACT_CONFIRM);
}

static void test_names(void)
{
    CHECK_STR(bala_mode_name(BALA_RUN), "RUN");
    CHECK_STR(bala_mode_name((bala_mode_t)99), "?");
    CHECK_STR(bala_fault_name(BALA_FAULT_RUNAWAY), "runaway");
}


/* AC21 ---------------------------------------------------------------------- */

static void test_arming_is_gated_by_the_pose_and_the_config(void)
{
    rig_t r;
    rig_init(&r, BALA_EST_COMP);
    r.in.imu.lean = 80.0f * DEG;
    rig_run(&r, 5.0f);
    CHECK(r.c.mode != BALA_ARMING && r.c.mode != BALA_RUN);
    CHECK(out_is_zero(&r.out));

    rig_init(&r, BALA_EST_COMP);
    r.in.imu.lean = 90.0f * DEG;
    rig_run(&r, 5.0f);
    CHECK(r.c.mode != BALA_ARMING && r.c.mode != BALA_RUN);

    memset(&r, 0, sizeof(r));
    bala_ctrl_cfg_t cfg = bala_ctrl_cfg_default();
    cfg.arm_s = 2.0f;
    cfg.arm_lean = 20.0f * DEG;
    bala_ctrl_init(&r.c, &cfg);
    r.in.imu.acc_norm = 1.0f;
    r.in.dt = DT;
    r.in.i2c_ok = true;
    r.in.calibrated = true;
    r.in.motors_enabled = true;
    r.in.imu.lean = 15.0f * DEG;
    int n = rig_arm(&r);
    CHECK(n >= 190 && n <= 215);
    CHECK_INT(r.c.mode, BALA_RUN);
}

/* AC17 ---------------------------------------------------------------------- */

static void capture_rig(rig_t *r, float lean_deg)
{
    rig_init(r, BALA_EST_COMP);
    r->in.motors_enabled = false;
    r->in.imu.lean = lean_deg * DEG;
    rig_run(r, 0.5f);
}

static void test_capture_averages_the_lean_and_sets_the_trim(void)
{
    rig_t r;
    capture_rig(&r, 3.0f);
    bala_ctrl_trim_set_deg(&r.c, 1.0f);
    r.c.trim_learned = 0.5f * DEG;
    bala_ctrl_capture_start(&r.c);
    CHECK_INT(r.c.cap, BALA_CAP_BUSY);
    rig_run(&r, 1.0f);
    CHECK_INT(r.c.cap, BALA_CAP_BUSY);
    rig_run(&r, 1.2f);
    CHECK_INT(r.c.cap, BALA_CAP_OK);
    CHECK(fabsf(r.c.cap_deg - 3.0f) < 0.1f);
    CHECK(fabsf(bala_ctrl_trim_user_deg(&r.c) - r.c.cap_deg) < 1e-4f);
    CHECK(bala_ctrl_trim_learned_deg(&r.c) == 0.0f);
}

static void test_capture_refuses_for_a_reason_each(void)
{
    rig_t r;
    capture_rig(&r, 3.0f);
    bala_ctrl_capture_start(&r.c);
    rig_run(&r, 0.5f);
    r.in.imu.lean_rate = 20.0f * DEG;
    rig_step(&r);
    CHECK_INT(r.c.cap, BALA_CAP_MOVING);
    CHECK(bala_ctrl_trim_user_deg(&r.c) == 0.0f);

    capture_rig(&r, 12.0f);
    bala_ctrl_capture_start(&r.c);
    rig_step(&r);
    CHECK_INT(r.c.cap, BALA_CAP_LEAN);

    capture_rig(&r, 3.0f);
    bala_ctrl_capture_start(&r.c);
    r.in.motors_enabled = true;
    rig_step(&r);
    CHECK_INT(r.c.cap, BALA_CAP_MOTORS);
    CHECK(bala_ctrl_trim_user_deg(&r.c) == 0.0f);
}

static void test_trim_capture_and_learned_trim_clamp_to_trim_max(void)
{
    rig_t r;
    memset(&r, 0, sizeof(r));
    bala_ctrl_cfg_t cfg = bala_ctrl_cfg_default();
    cfg.trim_max = 4.0f * DEG;
    bala_ctrl_init(&r.c, &cfg);
    bala_ctrl_trim_set_deg(&r.c, 9.0f);
    CHECK(fabsf(bala_ctrl_trim_user_deg(&r.c) - 4.0f) < 1e-4f);
    bala_ctrl_trim_set_deg(&r.c, -9.0f);
    CHECK(fabsf(bala_ctrl_trim_user_deg(&r.c) + 4.0f) < 1e-4f);
    bala_ctrl_trim_capture_deg(&r.c, 7.5f);
    CHECK(fabsf(bala_ctrl_trim_user_deg(&r.c) - 4.0f) < 1e-4f);
    bala_ctrl_trim_step(&r.c, 1000);
    CHECK(fabsf(bala_ctrl_trim_user_deg(&r.c) - 4.0f) < 1e-4f);
}

/* The learned trim, driven by a steady drift, stops at +-trim_max of the config, not at a constant. */
static void test_the_learned_trim_driven_to_its_clamp_stops_at_trim_max(void)
{
    static const float drift[2] = { -0.05f, 0.05f };
    for (int i = 0; i < 2; i++) {
        rig_t r;
        rig_init(&r, BALA_EST_COMP);
        r.c.cfg.trim_max = 4.0f * DEG;
        rig_arm(&r);
        rig_run(&r, 0.5f);
        float peak = 0.0f;
        for (int k = 0; k < 4000; k++) {
            r.in.imu.lean = r.c.trim_user + r.c.trim_learned;     /* the robot follows its balance point: at 4 degrees off, the lean term alone would saturate */
            feed_drift(&r, drift[i]);
            rig_step(&r);
            float t = bala_ctrl_trim_learned_deg(&r.c);
            if (fabsf(t) > peak) peak = fabsf(t);
        }
        CHECK(peak <= 4.0f + 1e-3f);
        CHECK(peak >= 4.0f - 1e-3f);
        CHECK((bala_ctrl_trim_learned_deg(&r.c) > 0.0f) == (drift[i] < 0.0f));
    }
}

/* A lean that is not a number is a fall with zero output and no re-arm while it stays so; the PWM of a NaN is 0. */
static void test_a_lean_that_is_not_finite_is_a_fall(void)
{
    for (int kind = 0; kind < 2; kind++) {
        rig_t r;
        rig_init(&r, kind ? BALA_EST_KALMAN : BALA_EST_COMP);
        rig_arm(&r);
        rig_run(&r, 0.3f);
        CHECK_INT(r.c.mode, BALA_RUN);
        r.in.imu.lean = NAN;
        rig_step(&r);
        CHECK_INT(r.c.mode, BALA_FALLEN);
        CHECK_INT(r.c.fault, BALA_FAULT_NONFINITE);
        CHECK(r.out.computed);
        CHECK(out_is_zero(&r.out));
        r.in.imu.lean = 0.0f;
        r.in.imu.lean_rate = 0.0f;
        rig_run(&r, 3.0f);
        CHECK(r.c.mode != BALA_RUN);
        CHECK(out_is_zero(&r.out));
    }
    rig_t r;
    rig_init(&r, BALA_EST_COMP);
    rig_arm(&r);
    r.in.imu.lean_rate = INFINITY;
    rig_step(&r);
    CHECK_INT(r.c.mode, BALA_FALLEN);
    CHECK_STR(bala_fault_name(BALA_FAULT_NONFINITE), "nonfinite");
    int m0 = 99, m1 = 99;
    bala_frame_t f = bala_frame_default();
    bala_frame_motors(&f, NAN, 0.5f, &m0, &m1);
    CHECK_INT(m0, 0);
    CHECK(m1 != 0);
    bala_frame_motors(&f, 0.5f, NAN, &m0, &m1);
    CHECK_INT(m1, 0);
    CHECK(m0 != 0);
}

int main(void)
{
    test_frame_lean_from_accelerometer();
    test_frame_gyro_and_yaw();
    test_frame_motors_and_counts();
    test_frame_swap_and_axes();
    test_a_motors_disabled_never_drives();
    test_b_arming_needs_a_calm_second();
    test_b_every_violation_restarts_the_window();
    test_dz_factor_zero_adds_no_lift();
    test_c_output_ramps_from_zero();
    test_d_fall_stops_and_rearming_needs_the_window();
    test_e_every_fault_is_a_fall_cleared_by_standing_up();
    test_a_fault_threshold_is_the_configs();
    test_a_lean_that_is_not_finite_is_a_fall();
    test_f_a_gap_fades_the_command_and_a_dead_bus_cuts_it();
    test_f_the_estimate_covers_the_missed_periods();
    test_f_after_a_long_gap_the_lean_comes_from_the_accelerometer();
    test_g_a_lifted_robot_is_cut_in_half_a_second_a_pushed_one_in_two();
    test_the_place_it_holds_follows_a_robot_that_is_carried_off();
    test_g_a_short_saturation_is_survived();
    test_h_disabling_zeroes_in_the_same_step();
    test_calibration_gates_the_start();
    test_headroom_never_clips_the_balance_term();
    test_integrators_hold_while_saturated();
    test_learned_trim_rate_and_clamp();
    test_the_learned_trim_driven_to_its_clamp_stops_at_trim_max();
    test_learned_trim_frozen_when_driven();
    test_learning_can_be_switched_off();
    test_user_trim_steps_clamp_and_add();
    test_tricks_need_run_and_calm();
    test_a_manual_command_aborts_a_trick();
    test_a_fall_and_a_disable_abort_a_trick();
    test_tilt_paths_are_identity_at_5hz();
    test_keys_trim_only_while_balancing();
    test_keys_menu_navigation();
    test_keys_remote_menu_item_is_a_plain_selection();
    test_keys_back_is_the_stop();
    test_keys_confirm_needs_validate_and_nothing_else();
    test_arming_is_gated_by_the_pose_and_the_config();
    test_capture_averages_the_lean_and_sets_the_trim();
    test_capture_refuses_for_a_reason_each();
    test_trim_capture_and_learned_trim_clamp_to_trim_max();
    test_names();
    return t_report("test_bala_ctrl");
}
