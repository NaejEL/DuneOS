#include "bala_run.h"

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "duneos/imu.h"
#include "duneos/m5bala.h"
#include "duneos/thread_place.h"

extern int usleep(unsigned int useconds);

#define STACK_BYTES      8192
#define CALIB_SAMPLES    200
#define CALIB_PERIOD_US  5000
#define CALIB_STRICT     3
#define WHEEL_STEP_MS    20
#define STOP_SLICE_MS    20
#define CALIB_RETRY_MS   200
/* Above the default task priority, below the WiFi task (the kernel lowers it to the ceiling): the
 * loop must not wait behind lwIP while the remote is driven. Core 1 is the one the radio is not on. */
#define THREAD_PRIO      20
#define THREAD_CORE      1

static uint32_t now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u);
}

/* Not now_us() / 1000: that wraps at 2^32 / 1000, which the modular age test of bala_cmd breaks on. */
static uint32_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u);
}

/* A conf value in thousandths (or hundredths, or whole) into the controller's field; angles are
 * degrees in the file and radians in the controller. */
static const struct {
    uint16_t conf, cfg, div;
    uint8_t  deg;
} s_cfg_map[] = {
#define M(c, g, d, dg) { offsetof(bala_conf_t, c), offsetof(bala_ctrl_cfg_t, g), d, dg }
    M(v_cmd_mmps, v_cmd_max, 1000, 0),        M(w_cmd_mrads, w_cmd_max, 1000, 0),
    M(dz_factor_milli, dz_factor, 1000, 0),   M(arm_lean_mdeg, arm_lean, 1000, 1),
    M(arm_rate_mdps, arm_rate, 1000, 1),      M(arm_time_ms, arm_s, 1000, 0),
    M(fall_lean_mdeg, fall_lean, 1000, 1),    M(gain_pct, gain, 100, 0),
    M(osc_min_mdeg, osc_min, 1000, 1),        M(osc_step_pct, osc_step, 100, 0),
    M(arm_speed_mmps, arm_speed, 1000, 0),    M(osc_growth_milli, osc_growth, 1000, 0),
    M(osc_swings, osc_swings, 0, 0),          M(gain_min_pct, gain_min, 100, 0),
    M(ramp_ms, ramp_s, 1000, 0),              M(hot_ms, hot_s, 1000, 0),
    M(runaway_pct, runaway_frac, 100, 0),     M(dt_max_milli, dt_max_periods, 1000, 0),
    M(i2c_fail_max, i2c_fail_max, 0, 0),      M(trim_step_mdeg, trim_step, 1000, 1),
    M(trim_max_mdeg, trim_max, 1000, 1),      M(trim_rate_mdps, trim_rate, 1000, 1),
    M(trim_freeze_mdeg, trim_freeze, 1000, 1), M(capture_time_ms, capture_s, 1000, 0),
#undef M
};

int bala_run_cfg(const bala_conf_t *conf, const bala_weights_t *weights, bala_ctrl_cfg_t *out)
{
    bala_ctrl_cfg_t cfg = bala_ctrl_cfg_default();
    cfg.period = 1.0f / (float)conf->rate_hz;
    cfg.frame = conf->frame;
    cfg.est_kind = conf->est;
    cfg.learn_trim = conf->learn_trim;
    for (size_t i = 0; i < sizeof(s_cfg_map) / sizeof(s_cfg_map[0]); i++) {
        int v = *(const int *)((const char *)conf + s_cfg_map[i].conf);
        void *dst = (char *)&cfg + s_cfg_map[i].cfg;
        if (!s_cfg_map[i].div) { *(int *)dst = v; continue; }
        float f = (float)v / (float)s_cfg_map[i].div;
        *(float *)dst = s_cfg_map[i].deg ? f * BALA_DEG : f;
    }
    bala_weights_t w = weights ? *weights : bala_weights_default();
    int rc = bala_ctrl_cfg_solve(&cfg, &w);
    *out = cfg;
    return rc;
}

static bool wheel_stop_ok(bala_run_t *r)
{
    pthread_mutex_lock(&r->mu);
    bool ok = !r->stop;
    pthread_mutex_unlock(&r->mu);
    return ok;
}

static bool wheel_ok(bala_run_t *r)
{
    pthread_mutex_lock(&r->mu);
    bool ok = !r->stop && r->motors_enabled;
    pthread_mutex_unlock(&r->mu);
    return ok;
}

/* Mean wheel counts over `ms`, polling the stop flag every WHEEL_STEP_MS. */
static int wheel_counts(bala_run_t *r, const bala_frame_t *f, unsigned ms)
{
    int total = 0;
    for (unsigned t = 0; t < ms && wheel_ok(r); t += WHEEL_STEP_MS) {
        usleep(WHEEL_STEP_MS * 1000u);
        int e0, e1, l, rt;
        if (m5bala_read_counts(r->hw->base_fd, &e0, &e1) != 0) continue;
        bala_frame_counts(f, e0, e1, &l, &rt);
        total += (l + rt) / 2;
    }
    return total;
}

static void wheel_test(bala_run_t *r, const bala_frame_t *f)
{
    static const int levels[3] = { 40, 70, 100 };
    bala_wheel_result_t res;
    memset(&res, 0, sizeof(res));
    int fd = r->hw->base_fd;
    for (int pwm = 10; pwm <= 90 && wheel_ok(r); pwm += 5) {
        (void)m5bala_set_motors(fd, pwm, pwm);
        if (wheel_counts(r, f, 120) >= 3) { res.pwm_dead = pwm; break; }
    }
    (void)m5bala_stop(fd);
    for (int i = 0; i < 3 && wheel_ok(r); i++) {
        usleep(200000);
        (void)m5bala_set_motors(fd, levels[i], levels[i]);
        res.cps[i] = wheel_counts(r, f, 500) * 2;
        (void)m5bala_stop(fd);
    }
    (void)m5bala_stop(fd);
    res.done = true;
    pthread_mutex_lock(&r->mu);
    r->snap.wheel = res;
    r->snap.wheel_busy = false;
    pthread_mutex_unlock(&r->mu);
}

/* The base is written to at least every keepalive_ms in every mode, calibration and the retry
 * sleeps included: they run on this thread, and the main loop is not turning meanwhile. */
static void keep_awake(bala_run_t *r)
{
    uint32_t t = now_ms();
    if (r->conf.keepalive_ms <= 0 || (uint32_t)(t - r->wr_ms) < (uint32_t)r->conf.keepalive_ms) return;
    pthread_mutex_lock(&r->mu);
    bool up = r->snap.base_ok;
    pthread_mutex_unlock(&r->mu);
    if (up && m5bala_set_motors(r->hw->base_fd, 0, 0) == 0) r->wr_ms = t;
}

static int stop_requested(void *ctx)
{
    keep_awake(ctx);
    return !wheel_stop_ok(ctx);
}

/* Sleeps `ms` in short slices so a stop request is honoured within one slice. */
static bool sleep_unless_stopped(bala_run_t *r, unsigned ms)
{
    for (unsigned t = 0; t < ms; t += STOP_SLICE_MS) {
        if (stop_requested(r)) return false;
        usleep(STOP_SLICE_MS * 1000u);
    }
    return !stop_requested(r);
}

static float ref_frac(float v, float full)
{
    if (full <= 0.0f) return 0.0f;
    float f = v / full;
    return f > 1.0f ? 1.0f : (f < -1.0f ? -1.0f : f);
}

static void fill_snap(bala_run_snap_t *s, const bala_ctrl_t *c, const bala_ctrl_out_t *o, bool enabled,
                      uint32_t dt_us, uint32_t dt_max, uint32_t overruns, uint32_t i2c_err)
{
    s->s.mode = c->mode;
    s->s.fault = c->fault;
    s->s.motors_on = enabled;
    s->s.calibrated = true;
    s->s.tilt_deg = c->est.lean / BALA_DEG;
    s->s.rate_dps = c->est.rate / BALA_DEG;
    s->s.trim_deg = bala_ctrl_trim_deg(c);
    s->s.heading_deg = c->est.heading / BALA_DEG;
    s->s.pos_m = c->est.x;
    s->s.vel_mps = c->est.v;
    s->s.out_l = o->u_l;
    s->s.out_r = o->u_r;
    s->s.dt_us = dt_us;
    s->s.dt_max_us = dt_max;
    s->s.overruns = overruns;
    s->s.i2c_err = i2c_err;
    s->trick_running = c->trick.id != BALA_TRICK_NONE;
    s->trick_id = c->trick.id;
    s->learn_trim = c->cfg.learn_trim;
    s->user_trim_deg = bala_ctrl_trim_user_deg(c);
    s->learned_trim_deg = bala_ctrl_trim_learned_deg(c);
    s->gain_pct = (int)(bala_ctrl_gain(c) * 100.0f + 0.5f);
    s->ref_speed = ref_frac(c->v_ref, c->cfg.v_cmd_max);
    s->ref_turn = ref_frac(c->rate_cmd, c->cfg.w_cmd_max);
    s->arm_frac = c->mode == BALA_ARMING ? ref_frac(c->arm_t, c->cfg.arm_s) : 0.0f;
    s->cap = c->cap;
    s->cap_deg = c->cap_deg;
}

/* One try at what is down: the IMU is opened again, the base probed and zeroed. */
static void link_try(bala_run_t *r, bool *imu_up, bool *base_up, bool *need_calib)
{
    bala_hw_t *hw = r->hw;
    if (!*imu_up) {
        if (hw->imu_open) imu_close(&hw->imu);
        hw->imu_open = imu_open(&hw->imu, NULL) == 0;
        *imu_up = hw->imu_open;
        if (*imu_up) *need_calib = true;
    }
    if (!*base_up) {
        *base_up = m5bala_probe(hw->base_fd) == 0;
        if (*base_up) (void)m5bala_stop(hw->base_fd);
    }
    pthread_mutex_lock(&r->mu);
    r->snap.imu_ok = *imu_up;
    r->snap.base_ok = *base_up;
    pthread_mutex_unlock(&r->mu);
}

/* The gyro bias, from a robot that is still: a robot that moves only delays the start (-EAGAIN
 * retries for as long as it takes, with a looser limit after CALIB_STRICT tries). 0, -ECANCELED
 * when stopped, or the sensor's error. */
static int calibrate(bala_run_t *r)
{
    for (int tries = 0;; tries++) {
        float p2p = (float)(tries < CALIB_STRICT ? r->conf.calib_still_mrads : r->conf.calib_hand_mrads) / 1000.0f;
        int rc = imu_calibrate_gyro_stoppable(&r->hw->imu, CALIB_SAMPLES, CALIB_PERIOD_US, p2p, stop_requested, r);
        if (rc != -EAGAIN) return rc;
        if (!sleep_unless_stopped(r, CALIB_RETRY_MS)) return -ECANCELED;
    }
}

/* Consecutive failures of one device: past the limit it is down until link_try finds it again. */
static void track(bool ok, int *fails, int max, bool *up)
{
    *fails = ok ? 0 : *fails + 1;
    if (*fails >= max) *up = false;
}

static void *control_main(void *arg)
{
    bala_run_t *r = arg;
    bala_hw_t *hw = r->hw;
    const bala_ctrl_cfg_t *cfg = &r->cfg;
    bool gains_refused = r->cfg_rc != 0;
    bala_ctrl_t c;
    bala_ctrl_init(&c, cfg);
    bala_ctrl_trim_set_deg(&c, (float)r->conf.trim_mdeg / 1000.0f);

    const uint32_t period_us = 1000000u / (uint32_t)r->conf.rate_hz;
    struct timespec next;
    clock_gettime(CLOCK_MONOTONIC, &next);
    uint32_t prev = now_us(), dt_max = 0, overruns = 0, i2c_err = 0;
    uint32_t last_try = now_ms() - (uint32_t)r->conf.retry_ms;
    r->wr_ms = now_ms();
    int last0 = 0, last1 = 0, want0 = 0, want1 = 0, imu_fails = 0, base_fails = 0;
    bool write_ok = true, was_live = false, imu_up = false, base_up = false, need_calib = false;
    bala_ctrl_out_t out;
    memset(&out, 0, sizeof(out));
    bala_ctrl_in_t in;
    memset(&in, 0, sizeof(in));
    in.imu.acc_norm = 1.0f;

    for (;;) {
        next.tv_nsec += (long)period_us * 1000L;
        while (next.tv_nsec >= 1000000000L) { next.tv_nsec -= 1000000000L; next.tv_sec++; }
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL);

        uint32_t t = now_us();
        uint32_t dt_us = t - prev;
        prev = t;
        if (dt_us > dt_max) dt_max = dt_us;
        if (dt_us > period_us + period_us / 2) {
            overruns++;
            clock_gettime(CLOCK_MONOTONIC, &next);
        }

        bool stop, enabled, wheel_req, capture_req;
        int steps, learn;
        float speed, turn;
        pthread_mutex_lock(&r->mu);
        stop = r->stop;
        enabled = r->motors_enabled;
        wheel_req = r->wheel_req;
        r->wheel_req = false;
        capture_req = r->capture_req;
        r->capture_req = false;
        steps = r->trim_steps;
        r->trim_steps = 0;
        learn = r->learn_req;
        r->learn_req = 0;
        uint32_t t_ms = now_ms();
        if (r->cmd.owned && r->cmd.owner == BALA_SRC_LOCAL) bala_cmd_post(&r->cmd, BALA_SRC_LOCAL, 0.0f, 0.0f, t_ms);
        if (bala_cmd_trick_orphaned(&r->cmd, t_ms)) bala_ctrl_trick_abort(&c);
        bala_cmd_step(&r->cmd, t_ms, (float)dt_us / 1e6f, &speed, &turn);
        bala_trick_id_t trick = bala_cmd_take_trick(&r->cmd);
        if (trick != BALA_TRICK_NONE) {
            r->snap.trick_reason = bala_ctrl_trick(&c, trick);
            if (r->snap.trick_reason == BALA_TRICK_OK) bala_cmd_trick_started(&r->cmd);
        }
        if (c.trick.id == BALA_TRICK_NONE && r->cmd.owned) bala_cmd_trick_done(&r->cmd);
        pthread_mutex_unlock(&r->mu);
        if (stop) break;

        if (steps) bala_ctrl_trim_step(&c, steps);
        if (learn) c.cfg.learn_trim = learn > 0;
        if (capture_req) bala_ctrl_capture_start(&c);

        if (wheel_req && enabled && !gains_refused && base_up && c.mode != BALA_RUN && c.mode != BALA_ARMING) {
            pthread_mutex_lock(&r->mu);
            r->snap.wheel_busy = true;
            pthread_mutex_unlock(&r->mu);
            wheel_test(r, &cfg->frame);
            clock_gettime(CLOCK_MONOTONIC, &next);
            prev = now_us();
            continue;
        }

        if ((!imu_up || !base_up) && (uint32_t)(t_ms - last_try) >= (uint32_t)r->conf.retry_ms) {
            last_try = t_ms;
            bool was_base = base_up;
            link_try(r, &imu_up, &base_up, &need_calib);
            if (base_up && !was_base) {
                base_fails = 0;
                write_ok = true;
                was_live = false;
                last0 = last1 = want0 = want1 = 0;
                r->wr_ms = t_ms;
            }
            if (imu_up) imu_fails = 0;
        }
        if (imu_up && need_calib) {
            int rc = calibrate(r);
            if (rc == -ECANCELED) break;
            need_calib = false;
            if (rc != 0) imu_up = false;
            clock_gettime(CLOCK_MONOTONIC, &next);
            prev = now_us();
            continue;
        }

        imu_sample_t s;
        int e0 = 0, e1 = 0;
        bool imu_ok = imu_up && imu_read(&hw->imu, &s) == 0;
        bool base_ok = base_up && m5bala_read_counts(hw->base_fd, &e0, &e1) == 0;
        if (imu_up) track(imu_ok, &imu_fails, r->conf.i2c_fail_max, &imu_up);
        if (base_up) track(base_ok, &base_fails, r->conf.i2c_fail_max, &base_up);
        if (!imu_up || !base_up) {
            pthread_mutex_lock(&r->mu);
            r->snap.imu_ok = imu_up;
            r->snap.base_ok = base_up;
            pthread_mutex_unlock(&r->mu);
        }
        in.calibrated = true;
        in.i2c_ok = imu_ok && base_ok && write_ok;
        if (!in.i2c_ok) i2c_err++;
        if (imu_ok) bala_frame_imu(&cfg->frame, s.accel, s.gyro, &in.imu);
        if (base_ok) bala_frame_counts(&cfg->frame, e0, e1, &in.left_counts, &in.right_counts);
        else in.left_counts = in.right_counts = 0;
        in.dt = (float)dt_us / 1e6f;
        in.motors_enabled = enabled && !gains_refused;
        in.speed = speed;
        in.turn = turn;

        bala_ctrl_step(&c, &in, &out);
        /* A failed write is retried every cycle until it lands: write_ok gates in.i2c_ok, so the
         * controller computes nothing while it is false, and a lost zero would leave the base
         * driving with the last PWM it accepted. */
        bool write = !write_ok;
        if (out.computed) {
            write = write || out.m0 != 0 || out.m1 != 0 || was_live || out.m0 != last0 || out.m1 != last1;
            want0 = out.m0;
            want1 = out.m1;
        }
        /* The base is written to at least every keepalive_ms, whatever the motors do: see
         * docs/dev/sdk/motor.md for why. */
        if (r->conf.keepalive_ms > 0 && (uint32_t)(t_ms - r->wr_ms) >= (uint32_t)r->conf.keepalive_ms) write = true;
        if (base_up && write) {
            write_ok = m5bala_set_motors(hw->base_fd, want0, want1) == 0;
            if (write_ok) {
                last0 = want0;
                last1 = want1;
                was_live = want0 != 0 || want1 != 0;
                r->wr_ms = t_ms;
            } else {
                i2c_err++;
            }
        }

        bala_rec_sample_t rs;
        bala_rec_sample_fill(&rs, t_ms, &c, &out, dt_us, speed, turn, (uint8_t)(r->cmd.newest + 1));
        pthread_mutex_lock(&r->mu);
        bala_run_snap_t *sn = &r->snap;
        fill_snap(sn, &c, &out, enabled && !gains_refused, dt_us, dt_max, overruns, i2c_err);
        sn->cmd_speed = speed;
        sn->cmd_turn = turn;
        bala_ring_push(&r->ring, &rs);
        pthread_mutex_unlock(&r->mu);
    }

    (void)m5bala_stop(hw->base_fd);
    return NULL;
}

int bala_run_start(bala_run_t *r, bala_hw_t *hw, const bala_conf_t *conf)
{
    return bala_run_start_weights(r, hw, conf, NULL);
}

int bala_run_start_weights(bala_run_t *r, bala_hw_t *hw, const bala_conf_t *conf,
                           const bala_weights_t *weights)
{
    memset(r, 0, sizeof(*r));
    if (weights) {
        r->weights = *weights;
        r->weights_set = true;
    }
    r->hw = hw;
    r->conf = *conf;
    r->cfg_rc = bala_run_cfg(conf, weights, &r->cfg);
    bala_cmd_init(&r->cmd, (uint32_t)conf->cmd_timeout_ms);
    unsigned n = bala_rec_ring_samples(conf);
    bala_rec_sample_t *mem = malloc(n * sizeof(*mem));
    if (!mem) return BALA_RUN_ERR_REC;
    bala_ring_init(&r->ring, mem, n);
    r->snap.s.mode = BALA_CALIB;
    r->snap.learn_trim = conf->learn_trim;
    r->snap.gains_failed = r->cfg_rc != 0;
    r->snap.imu_ok = r->snap.base_ok = true;
    int rc = pthread_mutex_init(&r->mu, NULL);
    if (rc != 0) {
        bala_run_free(r);
        return -rc;
    }
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, STACK_BYTES);
#if defined(__XTENSA__) || defined(__riscv)
    a.schedparam.sched_priority = THREAD_PRIO | (int)DUNEOS_SCHED_CORE(THREAD_CORE);
#endif
    rc = pthread_create(&r->thread, &a, control_main, r);
    pthread_attr_destroy(&a);
    if (rc != 0) {
        bala_run_free(r);
        return -rc;
    }
    r->started = true;
    return 0;
}

void bala_run_stop(bala_run_t *r)
{
    if (!r->started) return;
    pthread_mutex_lock(&r->mu);
    r->stop = true;
    r->motors_enabled = false;
    pthread_mutex_unlock(&r->mu);
    pthread_join(r->thread, NULL);
    r->started = false;
}

void bala_run_free(bala_run_t *r)
{
    free(r->ring.s);
    r->ring.s = NULL;
}

bala_ring_t *bala_run_ring(bala_run_t *r)
{
    return &r->ring;
}

void bala_run_snapshot(bala_run_t *r, bala_run_snap_t *out)
{
    pthread_mutex_lock(&r->mu);
    *out = r->snap;
    pthread_mutex_unlock(&r->mu);
}

void bala_run_set_enabled(bala_run_t *r, bool on)
{
    pthread_mutex_lock(&r->mu);
    r->motors_enabled = on;
    pthread_mutex_unlock(&r->mu);
}

void bala_run_post(bala_run_t *r, bala_src_t src, float speed, float turn)
{
    pthread_mutex_lock(&r->mu);
    bala_cmd_post(&r->cmd, src, speed, turn, now_ms());
    pthread_mutex_unlock(&r->mu);
}

void bala_run_trick_src(bala_run_t *r, bala_src_t src, bala_trick_id_t id)
{
    pthread_mutex_lock(&r->mu);
    bala_cmd_trick(&r->cmd, src, id, now_ms());
    pthread_mutex_unlock(&r->mu);
}

void bala_run_trick(bala_run_t *r, bala_trick_id_t id)
{
    bala_run_trick_src(r, BALA_SRC_LOCAL, id);
}

void bala_run_trim_step(bala_run_t *r, int steps)
{
    pthread_mutex_lock(&r->mu);
    r->trim_steps += steps;
    pthread_mutex_unlock(&r->mu);
}

void bala_run_set_learn(bala_run_t *r, bool on)
{
    pthread_mutex_lock(&r->mu);
    r->learn_req = on ? 1 : -1;
    pthread_mutex_unlock(&r->mu);
}

void bala_run_wheel_test(bala_run_t *r)
{
    pthread_mutex_lock(&r->mu);
    r->wheel_req = true;
    pthread_mutex_unlock(&r->mu);
}

void bala_run_capture(bala_run_t *r)
{
    pthread_mutex_lock(&r->mu);
    r->capture_req = true;
    pthread_mutex_unlock(&r->mu);
}
