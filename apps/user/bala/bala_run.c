#include "bala_run.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "bala_calib.h"
#include "bala_loopstat.h"
#include "duneos/m5bala.h"

/* Above lwIP's task (18), below the WiFi task; on a dual-core chip the other core from the radio's.
 * The kernel lowers the priority to its ceiling and drops the core on a single-core chip. */
#ifdef __XTENSA__
#include "duneos/thread_place.h"
#define BALA_THREAD_PRIO 20
#define BALA_THREAD_CORE 1
#define bala_place_thread(a) \
    ((a)->schedparam.sched_priority = (int)(BALA_THREAD_PRIO | DUNEOS_SCHED_CORE(BALA_THREAD_CORE)))
#else
#define bala_place_thread(a) ((void)(a))
#endif

extern int usleep(unsigned int useconds);

#define STACK_BYTES      8192
#define CALIB_SAMPLES    200
#define CALIB_PERIOD_US  5000
#define CALIB_MAX_P2P    BALA_CALIB_MAX_P2P_RADS
#define CALIB_TRIES      5
#define WHEEL_STEP_MS    20
#define STOP_SLICE_MS    20
#define CALIB_RETRY_MS   200

__attribute__((noinline)) static uint32_t ts_us(const struct timespec *ts)
{
    return (uint32_t)((uint64_t)ts->tv_sec * 1000000u + (uint64_t)ts->tv_nsec / 1000u);
}

static uint32_t now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts_us(&ts);
}

/* One out-of-line call per phase edge: the exec pool of the plain ESP32 has no bytes for four
 * inlined clock reads and compares. */
__attribute__((noinline)) static uint32_t lap(uint32_t *slot, uint32_t since)
{
    uint32_t t = now_us();
    bala_loopstat_note(slot, since, t);
    return t;
}

/* Not now_us() / 1000: that wraps at 2^32 / 1000, which the modular age test of bala_cmd breaks on. */
static uint32_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u);
}

int bala_run_cfg(const bala_conf_t *conf, const bala_weights_t *weights, bala_ctrl_cfg_t *out)
{
    bala_ctrl_cfg_t cfg = bala_ctrl_cfg_default();
    cfg.period = 1.0f / (float)conf->rate_hz;
    cfg.frame = conf->frame;
    cfg.est_kind = conf->est;
    cfg.learn_trim = conf->learn_trim;
    cfg.v_cmd_max = (float)conf->v_cmd_mmps / 1000.0f;
    cfg.w_cmd_max = (float)conf->w_cmd_mrads / 1000.0f;
    cfg.dz_factor = (float)conf->dz_factor_milli / 1000.0f;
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

static int stop_requested(void *ctx)
{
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
    s->ref_speed = ref_frac(c->v_ref, c->cfg.v_cmd_max);
    s->ref_turn = ref_frac(c->rate_cmd, c->cfg.w_cmd_max);
    s->arm_frac = c->mode == BALA_ARMING ? ref_frac(c->arm_t, c->cfg.arm_s) : 0.0f;
}

static void *control_main(void *arg)
{
    bala_run_t *r = arg;
    bala_hw_t *hw = r->hw;
    bala_ctrl_cfg_t cfg;
    bool gains_refused = bala_run_cfg(&r->conf, r->weights_set ? &r->weights : NULL, &cfg) != 0;
    if (gains_refused) {
        pthread_mutex_lock(&r->mu);
        r->snap.gains_failed = true;
        pthread_mutex_unlock(&r->mu);
    }
    bala_ctrl_t c;
    bala_ctrl_init(&c, &cfg);
    bala_ctrl_trim_set_deg(&c, (float)r->conf.trim_mdeg / 1000.0f);

    int calib = -EAGAIN;
    while (calib != 0) {
        for (int i = 0; i < CALIB_TRIES && calib != 0; i++) {
            calib = imu_calibrate_gyro_stoppable(&hw->imu, CALIB_SAMPLES, CALIB_PERIOD_US, CALIB_MAX_P2P,
                                                 stop_requested, r);
            if (calib == -ECANCELED) break;
            if (calib != 0 && !sleep_unless_stopped(r, CALIB_RETRY_MS)) {
                calib = -ECANCELED;
                break;
            }
        }
        if (calib == -ECANCELED) {
            (void)m5bala_stop(hw->base_fd);
            return NULL;
        }
        if (calib == 0) break;
        (void)m5bala_stop(hw->base_fd);
        pthread_mutex_lock(&r->mu);
        r->snap.calib_failed = true;
        r->calib_retry = false;
        pthread_mutex_unlock(&r->mu);
        bala_calib_step_t step = BALA_CALIB_WAIT;
        while (step == BALA_CALIB_WAIT) {
            usleep(STOP_SLICE_MS * 1000u);
            pthread_mutex_lock(&r->mu);
            bool retry = r->calib_retry;
            bool stop = r->stop;
            pthread_mutex_unlock(&r->mu);
            step = bala_calib_after_fail(stop, retry);
        }
        if (step == BALA_CALIB_STOP) return NULL;
        pthread_mutex_lock(&r->mu);
        r->snap.calib_failed = false;
        pthread_mutex_unlock(&r->mu);
    }

    const uint32_t period_us = 1000000u / (uint32_t)r->conf.rate_hz;
    struct timespec next;
    clock_gettime(CLOCK_MONOTONIC, &next);
    uint32_t prev = now_us(), dt_max = 0, overruns = 0, i2c_err = 0;
    int last0 = 0, last1 = 0, want0 = 0, want1 = 0;
    bool write_ok = true, was_live = false;
    bala_ctrl_out_t out;
    memset(&out, 0, sizeof(out));
    bala_ctrl_in_t in;
    memset(&in, 0, sizeof(in));
    in.calibrated = true;
    in.imu.acc_norm = 1.0f;

    for (;;) {
        next.tv_nsec += (long)period_us * 1000L;
        while (next.tv_nsec >= 1000000000L) { next.tv_nsec -= 1000000000L; next.tv_sec++; }
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL);

        uint32_t t = lap(&r->loop.wake, ts_us(&next));
        uint32_t dt_us = t - prev;
        prev = t;
        if (dt_us > dt_max) dt_max = dt_us;
        if (dt_us > period_us + period_us / 2) {
            overruns++;
            clock_gettime(CLOCK_MONOTONIC, &next);
        }

        bool stop, enabled, wheel_req;
        int steps, learn;
        float speed, turn;
        uint32_t t_mu = now_us();
        pthread_mutex_lock(&r->mu);
        (void)lap(&r->loop.mu, t_mu);
        stop = r->stop;
        enabled = r->motors_enabled;
        wheel_req = r->wheel_req;
        r->wheel_req = false;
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
        if (r->rec_ack) {
            r->rec_ack = false;
            r->snap.rec_ready = false;
        }
        pthread_mutex_unlock(&r->mu);
        if (stop) break;

        if (steps) bala_ctrl_trim_step(&c, steps);
        if (learn) c.cfg.learn_trim = learn > 0;

        if (wheel_req && enabled && !gains_refused && c.mode != BALA_RUN && c.mode != BALA_ARMING) {
            pthread_mutex_lock(&r->mu);
            r->snap.wheel_busy = true;
            pthread_mutex_unlock(&r->mu);
            wheel_test(r, &cfg.frame);
            clock_gettime(CLOCK_MONOTONIC, &next);
            prev = now_us();
            continue;
        }

        imu_sample_t s;
        int e0 = 0, e1 = 0;
        uint32_t t_io = now_us();
        bool imu_ok = imu_read(&hw->imu, &s) == 0;
        uint32_t t_imu = lap(&r->loop.imu, t_io);
        bool base_ok = m5bala_read_counts(hw->base_fd, &e0, &e1) == 0;
        (void)lap(&r->loop.base, t_imu);
        in.i2c_ok = imu_ok && base_ok && write_ok;
        if (!in.i2c_ok) i2c_err++;
        if (imu_ok) bala_frame_imu(&cfg.frame, s.accel, s.gyro, &in.imu);
        if (base_ok) bala_frame_counts(&cfg.frame, e0, e1, &in.left_counts, &in.right_counts);
        else in.left_counts = in.right_counts = 0;
        in.dt = (float)dt_us / 1e6f;
        in.motors_enabled = enabled && !gains_refused;
        in.speed = speed;
        in.turn = turn;

        bala_mode_t before = c.mode;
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
        if (write) {
            uint32_t t_w = now_us();
            write_ok = m5bala_set_motors(hw->base_fd, want0, want1) == 0;
            (void)lap(&r->loop.write, t_w);
            if (write_ok) {
                last0 = want0;
                last1 = want1;
                was_live = want0 != 0 || want1 != 0;
            } else {
                i2c_err++;
            }
        }

        pthread_mutex_lock(&r->mu);
        bala_run_snap_t *sn = &r->snap;
        fill_snap(sn, &c, &out, enabled && !gains_refused, dt_us, dt_max, overruns, i2c_err);
        sn->cmd_speed = speed;
        sn->cmd_turn = turn;
        if (!sn->rec_ready) {
            bala_rec_push(r->rec, &sn->s);
            bool ended = (c.mode == BALA_FALLEN || c.mode == BALA_FAULT) && before != c.mode &&
                         (before == BALA_RUN || before == BALA_ARMING || c.mode == BALA_FAULT);
            if (ended) sn->rec_ready = true;
        }
        pthread_mutex_unlock(&r->mu);
    }

    r->loop_overruns = overruns;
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
    bala_cmd_init(&r->cmd, (uint32_t)conf->cmd_timeout_ms);
    r->rec = malloc(sizeof(*r->rec));
    if (!r->rec) return BALA_RUN_ERR_REC;
    bala_rec_init(r->rec);
    r->snap.s.mode = BALA_CALIB;
    r->snap.learn_trim = conf->learn_trim;
    int rc = pthread_mutex_init(&r->mu, NULL);
    if (rc != 0) {
        free(r->rec);
        r->rec = NULL;
        return -rc;
    }
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, STACK_BYTES);
    bala_place_thread(&a);
    rc = pthread_create(&r->thread, &a, control_main, r);
    pthread_attr_destroy(&a);
    if (rc != 0) {
        free(r->rec);
        r->rec = NULL;
        return -rc;
    }
    r->started = true;
    return 0;
}

void bala_run_calib_retry(bala_run_t *r)
{
    pthread_mutex_lock(&r->mu);
    r->calib_retry = true;
    pthread_mutex_unlock(&r->mu);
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
    free(r->rec);
    r->rec = NULL;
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

void bala_run_rec_done(bala_run_t *r)
{
    pthread_mutex_lock(&r->mu);
    r->rec_ack = true;
    pthread_mutex_unlock(&r->mu);
}

const bala_rec_t *bala_run_rec(const bala_run_t *r)
{
    return r->rec;
}

int bala_run_loop_line(const bala_run_t *r, char *out, size_t cap)
{
    return bala_loopstat_format(out, cap, &r->loop, r->loop_overruns);
}
