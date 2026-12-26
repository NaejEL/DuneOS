/*
 * test_bala_run.c — the control thread (apps/user/bala/bala_run.c) over stubbed sensors and
 * a stubbed base: a gain solve that fails keeps the motors at zero, a stop request
 * during the gyro calibration or its retry pauses ends the thread at once with the base
 * zeroed, the base is written to at its keep-alive period whatever the motors do, and a base or
 * an IMU that does not answer is retried, never an exit.
 */
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "bala_run.h"
#include "duneos/imu.h"
#include "duneos/m5bala.h"
#include "tassert.h"

extern int usleep(unsigned int useconds);

/* The control loop reads a virtual CLOCK_MONOTONIC that only its own period sleep advances, by
 * exactly the period it asked for: however late the host schedules the thread, every cycle sees
 * dt == period, so the loop can neither overrun nor reach BALA_FAULT_DT. The sleep still takes the
 * real time, so the test's wall-clock waits mean what they did. The bounds the test measures
 * itself use CLOCK_MONOTONIC_RAW, which is not virtual. */
extern int __real_clock_gettime(clockid_t clk, struct timespec *ts);
static uint64_t g_virtual_ns;

static uint64_t ts_ns(const struct timespec *ts)
{
    return (uint64_t)ts->tv_sec * 1000000000u + (uint64_t)ts->tv_nsec;
}

int __wrap_clock_gettime(clockid_t clk, struct timespec *ts)
{
    if (clk != CLOCK_MONOTONIC) return __real_clock_gettime(clk, ts);
    uint64_t v = __atomic_load_n(&g_virtual_ns, __ATOMIC_ACQUIRE);
    ts->tv_sec = (time_t)(v / 1000000000u);
    ts->tv_nsec = (long)(v % 1000000000u);
    return 0;
}

int __wrap_clock_nanosleep(clockid_t clk, int flags, const struct timespec *req, struct timespec *rem)
{
    (void)clk; (void)flags; (void)rem;
    uint64_t target = ts_ns(req);
    uint64_t now = __atomic_load_n(&g_virtual_ns, __ATOMIC_ACQUIRE);
    if (target > now) {
        usleep((unsigned)((target - now) / 1000u));
        __atomic_store_n(&g_virtual_ns, target, __ATOMIC_RELEASE);
    }
    return 0;
}

extern void *__real_malloc(size_t n);
static size_t g_fail_malloc_size;
void *__wrap_malloc(size_t n)
{
    if (g_fail_malloc_size && n == g_fail_malloc_size) return NULL;
    return __real_malloc(n);
}

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static int  g_probe_fails, g_probe_calls, g_imu_open_fails, g_imu_open_calls, g_base_down;
static float g_accel_y, g_accel_z = 9.80665f;
#define WR_MAX 512
static long g_wr_ms[WR_MAX];
static int  g_wr_n;

static long mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

int imu_init_bus(imu_t *d, int fd, const imu_config_t *cfg)
{
    (void)d; (void)fd; (void)cfg;
    pthread_mutex_lock(&g_mu);
    g_imu_open_calls++;
    int rc = g_imu_open_fails > 0 ? (g_imu_open_fails--, -ENODEV) : 0;
    pthread_mutex_unlock(&g_mu);
    return rc;
}

int m5bala_probe(int fd)
{
    (void)fd;
    pthread_mutex_lock(&g_mu);
    g_probe_calls++;
    int rc = g_base_down ? -EIO : g_probe_fails > 0 ? (g_probe_fails--, -EIO) : 0;
    pthread_mutex_unlock(&g_mu);
    return rc;
}
static int  g_calib_mode;          /* 0 ok at once, 1 -EAGAIN at once, 2 still sampling */
static int  g_calib_running;
static int  g_calib_calls;
static int  g_nonzero_writes, g_stops, g_set_attempts, g_last_m0, g_imu_fail, g_count_reads;
static int  g_last_stop_after_calib;

enum { CAL_OK, CAL_EAGAIN, CAL_BUSY, CAL_EIO, CAL_SWING };

/* CAL_SWING: the gyro shows a swing of g_gyro_p2p rad/s, and a try over its limit is refused. */
static float g_gyro_p2p;
static float g_calib_limit[32];
static int   g_calib_limit_n;

int imu_calibrate_gyro_stoppable(imu_t *d, unsigned n, unsigned period_us, float max_p2p_rads,
                                 int (*stop)(void *ctx), void *ctx)
{
    (void)d; (void)period_us;
    pthread_mutex_lock(&g_mu);
    if (g_calib_limit_n < 32) g_calib_limit[g_calib_limit_n++] = max_p2p_rads;
    pthread_mutex_unlock(&g_mu);
    g_calib_calls++;
    if (g_calib_mode == CAL_SWING) return g_gyro_p2p > max_p2p_rads ? -EAGAIN : 0;
    if (g_calib_mode == CAL_OK) return 0;
    if (g_calib_mode == CAL_EAGAIN) return -EAGAIN;
    if (g_calib_mode == CAL_EIO) return -EIO;
    g_calib_running = 1;
    for (unsigned k = 0; k < n; k++) {
        if (stop(ctx)) {
            g_calib_running = 0;
            return -ECANCELED;
        }
        usleep(5000);
        __atomic_fetch_add(&g_virtual_ns, 5000000u, __ATOMIC_ACQ_REL);   /* a real calibration takes real time: the clock the app reads moves with it */
    }
    g_calib_running = 0;
    return -EAGAIN;
}

int imu_read(imu_t *d, imu_sample_t *out)
{
    (void)d;
    memset(out, 0, sizeof(*out));
    if (__atomic_load_n(&g_imu_fail, __ATOMIC_ACQUIRE)) return -EIO;
    out->accel[1] = g_accel_y;
    out->accel[2] = g_accel_z;
    return 0;
}

int m5bala_set_motors(int fd, int m0, int m1)
{
    (void)fd;
    pthread_mutex_lock(&g_mu);
    g_set_attempts++;
    int rc = g_base_down == 1 ? -EIO : 0;
    if (!rc) {
        if (m0 != 0 || m1 != 0) g_nonzero_writes++;
        g_last_m0 = m0;
        if (g_wr_n < WR_MAX) g_wr_ms[g_wr_n++] = mono_ms();
    }
    pthread_mutex_unlock(&g_mu);
    return rc;
}

int m5bala_read_counts(int fd, int *e0, int *e1)
{
    (void)fd;
    *e0 = *e1 = 0;
    __atomic_add_fetch(&g_count_reads, 1, __ATOMIC_ACQ_REL);
    return g_base_down ? -EIO : 0;
}

/* The power chip's keep-on bit: what the thread asks, and what it asks at its end. */
static int  g_ip_bit, g_ip_fail, g_ip_set_calls, g_ip_clear_calls;
static long g_ip_ms[WR_MAX];

int m5bala_boost_keep_on(int fd, bool on)
{
    (void)fd;
    pthread_mutex_lock(&g_mu);
    int rc = g_ip_fail ? -EIO : g_ip_bit;
    if (on) {
        if (g_ip_set_calls < WR_MAX) g_ip_ms[g_ip_set_calls] = mono_ms();
        g_ip_set_calls++;
    } else {
        g_ip_clear_calls++;
    }
    if (!g_ip_fail) g_ip_bit = on;
    pthread_mutex_unlock(&g_mu);
    return rc;
}

int m5bala_stop(int fd)
{
    (void)fd;
    pthread_mutex_lock(&g_mu);
    g_stops++;
    g_last_stop_after_calib = !g_calib_running;
    pthread_mutex_unlock(&g_mu);
    return 0;
}

static void reset(int calib_mode)
{
    g_calib_mode = calib_mode;
    g_calib_running = 0;
    g_calib_calls = 0;
    g_nonzero_writes = g_stops = g_set_attempts = 0;
    g_last_stop_after_calib = 0;
    g_last_m0 = g_imu_fail = g_count_reads = 0;
    g_probe_fails = g_probe_calls = g_imu_open_fails = g_imu_open_calls = g_base_down = 0;
    g_accel_y = 0.0f;
    g_accel_z = 9.80665f;
    g_wr_n = 0;
    g_gyro_p2p = 0.0f;
    g_calib_limit_n = 0;
    g_ip_bit = g_ip_fail = g_ip_set_calls = g_ip_clear_calls = 0;
}

static long elapsed_ms(const struct timespec *a, const struct timespec *b)
{
    return (b->tv_sec - a->tv_sec) * 1000L + (b->tv_nsec - a->tv_nsec) / 1000000L;
}

/* The thread runs on the host's scheduler: a busy machine starts it late, so a
 * state is waited for with a generous cap instead of a fixed sleep. A state that
 * must NOT happen is still judged after the same wall time as before. */
#define SETTLE_CAP_MS 30000

static void settle(bala_run_t *r, bala_run_snap_t *s, bool (*done)(const bala_run_snap_t *))
{
    for (int waited = 0; waited < SETTLE_CAP_MS; waited += 10) {
        bala_run_snapshot(r, s);
        if (done(s)) return;
        usleep(10 * 1000);
    }
    bala_run_snapshot(r, s);
}

static bool solve_failed(const bala_run_snap_t *s) { return s->gains_failed; }
static bool running(const bala_run_snap_t *s) { return s->s.motors_on && s->s.mode == BALA_RUN; }
static bool command_expired(const bala_run_snap_t *s) { return running(s) && s->cmd_speed == 0.0f; }

static void wait_for_int(const int *what, int want)
{
    for (int waited = 0; waited < SETTLE_CAP_MS && *what != want; waited += 10) usleep(10 * 1000);
}

static void test_cfg_reports_a_failed_solve(void)
{
    bala_conf_t conf = bala_conf_default();
    bala_ctrl_cfg_t cfg;
    CHECK_INT(bala_run_cfg(&conf, NULL, &cfg), 0);
    CHECK(cfg.period == 1.0f / (float)conf.rate_hz);

    /* A non-positive control weight has no Riccati solution: -EINVAL, not the 100 Hz gains. */
    bala_weights_t bad = bala_weights_default();
    bad.r = 0.0f;
    conf.rate_hz = 200;
    CHECK(bala_run_cfg(&conf, &bad, &cfg) != 0);
    CHECK(cfg.period == 1.0f / 200.0f);
}

/* With no bala.conf the robot runs with the gains it stood with. */
static void test_the_defaults_are_the_settings_that_stood(void)
{
    bala_conf_t conf = bala_conf_default();
    bala_ctrl_cfg_t cfg;
    CHECK_INT(bala_run_cfg(&conf, NULL, &cfg), 0);
    const float k[BALA_NX] = { -9.945628f, -11.348318f, -8.778412f, -0.489306f, 0.276249f };
    for (int i = 0; i < BALA_NX; i++) CHECK(fabsf(cfg.K[i] / k[i] - 1.0f) < 1e-4f);
    CHECK(fabsf(cfg.dz_factor - 1.2f) < 1e-6f);
    CHECK(cfg.dt_max_periods == 10.0f);
    CHECK_INT(cfg.i2c_fail_max, 10);
    CHECK_INT(conf.rearm, 1);
    CHECK_INT(conf.max_run_s, 0);
}

/* The per-term percents scale the solved gains one term at a time, on top of `gain`. */
static void test_percent_keys_scale_each_term_of_the_solved_gains(void)
{
    bala_conf_t conf = bala_conf_default();
    bala_ctrl_cfg_t base = bala_ctrl_cfg_default(), cfg;
    CHECK_INT(bala_conf_parse(&conf, "k_pos = 0\nk_vel = 50\nk_lean = 100\nk_rate = 300\nk_prev = 25.5\n"), 0);
    CHECK_INT(bala_run_cfg(&conf, NULL, &cfg), 0);
    CHECK(cfg.K[0] == 0.0f);
    CHECK(fabsf(cfg.K[1] - 0.5f * base.K[1]) < 1e-5f);
    CHECK(cfg.K[2] == base.K[2]);
    CHECK(fabsf(cfg.K[3] - 3.0f * base.K[3]) < 1e-5f);
    CHECK(fabsf(cfg.K[4] - 0.255f * base.K[4]) < 1e-5f);
    CHECK(cfg.gain == 1.0f);
}

/* Nothing a tuning session sends starts the motors: a settings file with every key it knows (and the ones that
 * pretend to enable the motors), then speed commands and tricks as the remote sends them, on a run nobody enabled:
 * the flag stays off, and not one non-zero frame reaches the base. */
static void test_settings_and_remote_requests_never_start_the_motors(void)
{
    reset(CAL_OK);
    bala_conf_t conf = bala_conf_default();
    conf.rate_hz = 200;
    CHECK_INT(bala_conf_parse(&conf, "motors = 1\nmotors_on = 1\nenable = 1\nenabled = 1\nmotors_off = 0\n"
                                     "k_pos = 300\nk_vel = 300\nk_lean = 300\nk_rate = 300\nk_prev = 300\n"
                                     "gain = 200\ndz_factor = 0\nmax_run_s = 15\nremote = 1\n"), 0);
    bala_hw_t hw;
    memset(&hw, 0, sizeof(hw));
    bala_run_t r;
    CHECK_INT(bala_run_start(&r, &hw, &conf), 0);
    bala_run_snap_t s;
    for (int i = 0; i < 6; i++) {
        bala_run_post(&r, BALA_SRC_REMOTE, 1.0f, 1.0f);
        bala_run_trick_src(&r, BALA_SRC_REMOTE, BALA_TRICK_STEP_FWD);
        usleep(100 * 1000);
        bala_run_snapshot(&r, &s);
        CHECK(!s.s.motors_on);
    }
    CHECK_INT(g_nonzero_writes, 0);
    bala_run_stop(&r);
    CHECK_INT(g_nonzero_writes, 0);
}

static void test_a_failed_solve_never_arms_and_keeps_the_motors_at_zero(void)
{
    reset(CAL_OK);
    bala_conf_t conf = bala_conf_default();
    conf.rate_hz = 200;
    bala_weights_t bad = bala_weights_default();
    bad.r = 0.0f;
    bala_hw_t hw;
    memset(&hw, 0, sizeof(hw));
    bala_run_t r;
    CHECK_INT(bala_run_start_weights(&r, &hw, &conf, &bad), 0);
    bala_run_set_enabled(&r, true);
    bala_run_snap_t s;
    settle(&r, &s, solve_failed);
    usleep(1700 * 1000);
    bala_run_snapshot(&r, &s);
    CHECK(s.gains_failed);
    CHECK(s.s.mode != BALA_ARMING && s.s.mode != BALA_RUN);
    CHECK(!s.s.motors_on);
    bala_run_stop(&r);
    CHECK_INT(g_nonzero_writes, 0);
    CHECK(g_stops >= 1);
}

static void test_the_same_setup_with_solved_gains_does_arm(void)
{
    reset(CAL_OK);
    bala_conf_t conf = bala_conf_default();
    conf.rate_hz = 200;
    bala_hw_t hw;
    memset(&hw, 0, sizeof(hw));
    bala_run_t r;
    CHECK_INT(bala_run_start(&r, &hw, &conf), 0);
    bala_run_set_enabled(&r, true);
    bala_run_snap_t s;
    settle(&r, &s, running);
    CHECK(!s.gains_failed);
    CHECK(s.s.mode == BALA_RUN);
    bala_run_stop(&r);
}

static void test_remote_commands_leave_the_enabled_flag_alone(void)
{
    reset(CAL_OK);
    bala_conf_t conf = bala_conf_default();
    conf.rate_hz = 200;
    bala_hw_t hw;
    memset(&hw, 0, sizeof(hw));
    bala_run_t r;
    CHECK_INT(bala_run_start(&r, &hw, &conf), 0);
    bala_run_set_enabled(&r, true);
    bala_run_snap_t s;
    settle(&r, &s, running);
    CHECK(s.s.motors_on);
    CHECK(s.s.mode == BALA_RUN);

    /* Everything the remote can do to the run: a speed command, a trick, then silence. */
    for (int i = 0; i < 6; i++) {
        bala_run_post(&r, BALA_SRC_REMOTE, 0.5f, 0.0f);
        bala_run_trick_src(&r, BALA_SRC_REMOTE, BALA_TRICK_STEP_FWD);
        usleep(50 * 1000);
        bala_run_snapshot(&r, &s);
        CHECK(s.s.motors_on);
        CHECK(s.s.mode == BALA_RUN);
    }
    settle(&r, &s, command_expired);
    CHECK(s.s.motors_on);
    CHECK(s.s.mode == BALA_RUN);
    CHECK(s.cmd_speed == 0.0f);
    bala_run_stop(&r);
}

static void test_stop_during_calibration_samples(void)
{
    reset(CAL_BUSY);
    bala_conf_t conf = bala_conf_default();
    bala_hw_t hw;
    memset(&hw, 0, sizeof(hw));
    bala_run_t r;
    CHECK_INT(bala_run_start(&r, &hw, &conf), 0);
    wait_for_int(&g_calib_running, 1);
    CHECK(g_calib_running);
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC_RAW, &t0);
    bala_run_stop(&r);
    clock_gettime(CLOCK_MONOTONIC_RAW, &t1);
    CHECK(elapsed_ms(&t0, &t1) < 500);
    CHECK(!g_calib_running);
    CHECK(g_stops >= 1);
    CHECK(g_last_stop_after_calib);
    CHECK_INT(g_nonzero_writes, 0);
    bala_run_snap_t s;
    bala_run_snapshot(&r, &s);
    CHECK(!s.failed);
}

static void test_stop_during_the_retry_pause(void)
{
    reset(CAL_EAGAIN);
    bala_conf_t conf = bala_conf_default();
    bala_hw_t hw;
    memset(&hw, 0, sizeof(hw));
    bala_run_t r;
    CHECK_INT(bala_run_start(&r, &hw, &conf), 0);
    wait_for_int(&g_calib_calls, 1);
    CHECK_INT(g_calib_calls, 1);
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC_RAW, &t0);
    bala_run_stop(&r);
    clock_gettime(CLOCK_MONOTONIC_RAW, &t1);
    CHECK(elapsed_ms(&t0, &t1) < 150);
    CHECK_INT(g_calib_calls, 1);
    CHECK(g_stops >= 1);
    bala_run_snap_t s;
    bala_run_snapshot(&r, &s);
    CHECK(!s.failed);
}

static void test_a_robot_that_keeps_moving_only_delays_the_start(void)
{
    reset(CAL_EAGAIN);
    bala_conf_t conf = bala_conf_default();
    bala_hw_t hw;
    memset(&hw, 0, sizeof(hw));
    bala_run_t r;
    CHECK_INT(bala_run_start(&r, &hw, &conf), 0);
    bala_run_snap_t s;
    usleep(2500 * 1000);
    bala_run_snapshot(&r, &s);
    CHECK(!s.failed);
    CHECK(g_calib_calls > 5);
    bala_run_stop(&r);
    CHECK(g_stops >= 1);
}

static void test_a_sensor_error_at_calibration_is_retried_not_fatal(void)
{
    reset(CAL_EIO);
    bala_conf_t conf = bala_conf_default();
    conf.retry_ms = 200;
    bala_hw_t hw;
    memset(&hw, 0, sizeof(hw));
    bala_run_t r;
    CHECK_INT(bala_run_start(&r, &hw, &conf), 0);
    bala_run_snap_t s;
    bool saw_problem = false;
    for (int i = 0; i < 40; i++) {
        usleep(50 * 1000);
        bala_run_snapshot(&r, &s);
        CHECK(!s.failed);
        if (!s.imu_ok) saw_problem = true;
    }
    CHECK(saw_problem);
    CHECK(g_calib_calls >= 3);
    CHECK(g_imu_open_calls >= 3);
    bala_run_stop(&r);
    bala_run_free(&r);
    CHECK(g_stops >= 1);
}

static void test_no_memory_for_the_recorder_refuses_to_start()
{
    bala_conf_t conf = bala_conf_default();
    bala_hw_t hw;
    memset(&hw, 0, sizeof(hw));
    bala_run_t r;
    int calls_before = g_calib_calls;
    g_fail_malloc_size = bala_rec_ring_samples(&conf) * sizeof(bala_rec_sample_t);
    CHECK_INT(bala_run_start(&r, &hw, &conf), BALA_RUN_ERR_REC);
    CHECK(BALA_RUN_ERR_REC != -ENOMEM);
    g_fail_malloc_size = 0;
    CHECK(!r.started);
    usleep(50 * 1000);
    CHECK_INT(g_calib_calls, calls_before);
}

static void test_the_ring_is_one_allocation_within_the_pool_bound_freed_by_the_owner()
{
    bala_conf_t conf = bala_conf_default();
    bala_hw_t hw;
    memset(&hw, 0, sizeof(hw));
    bala_run_t r;
    CHECK_INT(bala_run_start(&r, &hw, &conf), 0);
    CHECK(bala_run_ring(&r)->s != NULL);
    CHECK(bala_run_ring(&r)->cap * sizeof(bala_rec_sample_t) <= 6416 + 1024);
    bala_run_stop(&r);
    CHECK(bala_run_ring(&r)->s != NULL);
    bala_run_free(&r);
    CHECK(bala_run_ring(&r)->s == NULL);
}

static void test_every_period_is_recorded_and_the_loop_never_waits_on_the_reader(void)
{
    reset(CAL_OK);
    bala_conf_t conf = bala_conf_default();
    bala_hw_t hw;
    memset(&hw, 0, sizeof(hw));
    bala_run_t r;
    CHECK_INT(bala_run_start(&r, &hw, &conf), 0);
    usleep(2000 * 1000);
    bala_run_stop(&r);
    bala_ring_t *ring = bala_run_ring(&r);
    unsigned held = 0;
    bala_rec_sample_t s, prev;
    memset(&prev, 0, sizeof(prev));
    while (bala_ring_pop(ring, &s)) {
        if (held) CHECK(s.t_ms >= prev.t_ms);
        prev = s;
        held++;
    }
    CHECK_INT(held, ring->cap);
    CHECK(bala_ring_drops(ring) > 0);
    bala_run_free(&r);
}

/* Waits for a condition, polling, for at most `ms`: a loaded machine delays it, never fails it. */
#define WAIT_UNTIL(cond, ms) \
    do { for (int w_ = 0; w_ < (ms) / 10 && !(cond); w_++) usleep(10 * 1000); } while (0)

/* The base is written to at the keep-alive period in IDLE and in FALLEN, with the motors at 0:
 * the period is held to the spec's tolerance of one period: a gap is never shorter than the period and never
 * longer than two, so a window of ten periods holds at least five writes (a gap of two periods all along)
 * and at most eleven. */
static void check_keepalive_period(const long *at, int from, int to, long period)
{
    CHECK(to - from >= 5);
    for (int i = from + 1; i < to; i++) {
        long d = at[i] - at[i - 1];
        CHECK(d >= period - 5 && d <= 2 * period);
    }
}

#define CHECK_KEEP_COUNT(from, to, period, window) \
    CHECK((to) - (from) >= (window) / (2 * (period)) && (to) - (from) <= (window) / (period) + 1)

static void test_keepalive_writes_in_idle_and_in_fallen(void)
{
    reset(CAL_OK);
    bala_conf_t conf = bala_conf_default();
    conf.keepalive_ms = 100;
    bala_hw_t hw;
    memset(&hw, 0, sizeof(hw));
    bala_run_t r;
    CHECK_INT(bala_run_start(&r, &hw, &conf), 0);
    usleep(300 * 1000);
    int from = g_wr_n;
    usleep(1000 * 1000);
    int to = g_wr_n;
    bala_run_snap_t s;
    bala_run_snapshot(&r, &s);
    CHECK(!s.s.motors_on);
    CHECK(s.s.mode == BALA_IDLE || s.s.mode == BALA_CALIB);
    CHECK_INT(g_nonzero_writes, 0);
    CHECK_KEEP_COUNT(from, to, 100, 1000);
    check_keepalive_period(g_wr_ms, from, to, 100);

    bala_run_set_enabled(&r, true);
    usleep(1500 * 1000);
    bala_run_snapshot(&r, &s);
    CHECK_INT(s.s.mode, BALA_RUN);
    g_accel_y = 9.80665f;
    g_accel_z = 0.0f;
    usleep(1500 * 1000);
    bala_run_snapshot(&r, &s);
    CHECK_INT(s.s.mode, BALA_FALLEN);
    from = g_wr_n;
    usleep(1000 * 1000);
    to = g_wr_n;
    CHECK_KEEP_COUNT(from, to, 100, 1000);
    check_keepalive_period(g_wr_ms, from, to, 100);
    bala_run_stop(&r);
    bala_run_free(&r);
}

static void test_keepalive_continues_while_the_gyro_is_calibrating(void)
{
    reset(CAL_BUSY);
    bala_conf_t conf = bala_conf_default();
    conf.keepalive_ms = 100;
    bala_hw_t hw;
    memset(&hw, 0, sizeof(hw));
    bala_run_t r;
    CHECK_INT(bala_run_start(&r, &hw, &conf), 0);
    usleep(300 * 1000);
    int from = g_wr_n;
    usleep(1000 * 1000);
    int to = g_wr_n;
    CHECK(g_calib_calls >= 1);
    CHECK_KEEP_COUNT(from, to, 100, 1000);
    check_keepalive_period(g_wr_ms, from, to, 100);
    CHECK_INT(g_nonzero_writes, 0);
    bala_run_stop(&r);
    bala_run_free(&r);
}

static void test_a_zero_keepalive_period_writes_nothing_while_still(void)
{
    reset(CAL_OK);
    bala_conf_t conf = bala_conf_default();
    conf.keepalive_ms = 0;
    bala_hw_t hw;
    memset(&hw, 0, sizeof(hw));
    bala_run_t r;
    CHECK_INT(bala_run_start(&r, &hw, &conf), 0);
    usleep(600 * 1000);
    int from = g_wr_n;
    usleep(600 * 1000);
    CHECK_INT(g_wr_n - from, 0);
    bala_run_stop(&r);
    bala_run_free(&r);
}

/* The power chip's keep-on is asserted at the keep-alive period, with no base write in that mode,
 * and is put back at the exit when this run had to set it. */
static void test_the_boost_keep_on_runs_at_its_period_and_is_put_back_at_exit(void)
{
    reset(CAL_OK);
    bala_conf_t conf = bala_conf_default();
    conf.keepalive_ms = 100;
    conf.keep_mode = 2;
    bala_hw_t hw;
    memset(&hw, 0, sizeof(hw));
    bala_run_t r;
    CHECK_INT(bala_run_start(&r, &hw, &conf), 0);
    WAIT_UNTIL(g_ip_set_calls >= 10, 4000);
    CHECK(g_ip_set_calls >= 10);
    CHECK_INT(g_ip_bit, 1);
    CHECK_INT(g_wr_n, 0);
    check_keepalive_period(g_ip_ms, 0, 10, 100);
    CHECK_INT(g_ip_clear_calls, 0);
    bala_run_stop(&r);
    bala_run_free(&r);
    CHECK_INT(g_ip_clear_calls, 1);
    CHECK_INT(g_ip_bit, 0);
}

static void test_the_power_chip_is_left_alone_while_balancing(void)
{
    reset(CAL_OK);
    bala_conf_t conf = bala_conf_default();
    conf.keepalive_ms = 100;
    bala_hw_t hw;
    memset(&hw, 0, sizeof(hw));
    bala_run_t r;
    CHECK_INT(bala_run_start(&r, &hw, &conf), 0);
    bala_run_set_enabled(&r, true);
    bala_run_snap_t s;
    settle(&r, &s, running);
    CHECK(running(&s));
    CHECK(g_ip_set_calls > 0);
    int before = g_ip_set_calls;
    usleep(1000 * 1000);
    CHECK_INT(g_ip_set_calls, before);
    bala_run_stop(&r);
    bala_run_free(&r);
    CHECK_INT(g_ip_clear_calls, 1);
}

static void test_a_keep_on_the_person_already_had_is_left_alone(void)
{
    reset(CAL_OK);
    g_ip_bit = 1;
    bala_conf_t conf = bala_conf_default();
    conf.keepalive_ms = 100;
    conf.keep_mode = 2;
    bala_hw_t hw;
    memset(&hw, 0, sizeof(hw));
    bala_run_t r;
    CHECK_INT(bala_run_start(&r, &hw, &conf), 0);
    WAIT_UNTIL(g_ip_set_calls >= 3, 4000);
    CHECK(g_ip_set_calls >= 3);
    bala_run_stop(&r);
    bala_run_free(&r);
    CHECK_INT(g_ip_clear_calls, 0);
    CHECK_INT(g_ip_bit, 1);

    /* The chip refusing the write: nothing was changed, so nothing is put back. */
    reset(CAL_OK);
    g_ip_fail = 1;
    CHECK_INT(bala_run_start(&r, &hw, &conf), 0);
    WAIT_UNTIL(g_ip_set_calls >= 3, 4000);
    bala_run_stop(&r);
    bala_run_free(&r);
    CHECK(g_ip_set_calls >= 3);
    CHECK_INT(g_ip_clear_calls, 0);
}

static void test_each_keep_alive_candidate_is_off_when_its_key_is_off(void)
{
    static const struct { int mode, period, base, boost; } k[] = {
        { 0, 100, 0, 0 }, { 1, 100, 1, 0 }, { 2, 100, 0, 1 }, { 3, 100, 1, 1 }, { 3, 0, 0, 0 },
    };
    for (unsigned i = 0; i < sizeof(k) / sizeof(k[0]); i++) {
        reset(CAL_OK);
        bala_conf_t conf = bala_conf_default();
        conf.keepalive_ms = k[i].period;
        conf.keep_mode = k[i].mode;
        bala_hw_t hw;
        memset(&hw, 0, sizeof(hw));
        bala_run_t r;
        CHECK_INT(bala_run_start(&r, &hw, &conf), 0);
        usleep(900 * 1000);
        bala_run_stop(&r);
        bala_run_free(&r);
        CHECK_INT(g_wr_n > 0, k[i].base);
        CHECK_INT(g_ip_set_calls > 0, k[i].boost);
        CHECK_INT(g_ip_clear_calls, k[i].boost);
    }
}

/* A gyro swing between calib_still and calib_hand is refused for CALIB_STRICT tries and
 * accepted on the next; one above calib_hand is refused for as long as it lasts. */
static void test_a_hand_held_swing_is_accepted_on_the_fourth_try(void)
{
    reset(CAL_SWING);
    g_gyro_p2p = 0.2f;
    bala_conf_t conf = bala_conf_default();
    bala_hw_t hw;
    memset(&hw, 0, sizeof(hw));
    bala_run_t r;
    CHECK_INT(bala_run_start(&r, &hw, &conf), 0);
    WAIT_UNTIL(g_calib_calls >= 4, 6000);
    usleep(1000 * 1000);
    bala_run_snap_t s;
    bala_run_snapshot(&r, &s);
    CHECK_INT(g_calib_calls, 4);
    for (int i = 0; i < 3; i++) CHECK(g_calib_limit[i] == (float)conf.calib_still_mrads / 1000.0f);
    CHECK(g_calib_limit[3] == (float)conf.calib_hand_mrads / 1000.0f);
    CHECK(s.imu_ok && !s.failed);
    bala_run_stop(&r);
    bala_run_free(&r);
}

static void test_a_swing_above_the_hand_limit_retries_and_never_fails(void)
{
    reset(CAL_SWING);
    g_gyro_p2p = 0.8f;
    bala_conf_t conf = bala_conf_default();
    bala_hw_t hw;
    memset(&hw, 0, sizeof(hw));
    bala_run_t r;
    CHECK_INT(bala_run_start(&r, &hw, &conf), 0);
    WAIT_UNTIL(g_calib_calls >= 7, 8000);
    CHECK(g_calib_calls >= 7);
    bala_run_snap_t s;
    bala_run_snapshot(&r, &s);
    CHECK(!s.failed);
    CHECK(s.imu_ok);
    for (int i = 3; i < 7; i++) CHECK(g_calib_limit[i] == (float)conf.calib_hand_mrads / 1000.0f);

    g_gyro_p2p = 0.2f;                       /* the hand steadies: the next try takes */
    int calls = g_calib_calls;
    usleep(900 * 1000);
    CHECK(g_calib_calls <= calls + 5 && g_calib_calls > calls);
    int settled = g_calib_calls;
    usleep(900 * 1000);
    CHECK_INT(g_calib_calls, settled);
    bala_run_stop(&r);
    bala_run_free(&r);
}

/* A base or an IMU that does not answer is shown and retried; the thread never ends on it. */
static void test_a_sleeping_base_is_retried_until_it_answers_then_rearms(void)
{
    reset(CAL_OK);
    g_probe_fails = 3;
    bala_conf_t conf = bala_conf_default();
    conf.retry_ms = 200;
    bala_hw_t hw;
    memset(&hw, 0, sizeof(hw));
    bala_run_t r;
    CHECK_INT(bala_run_start(&r, &hw, &conf), 0);
    bala_run_set_enabled(&r, true);
    bala_run_snap_t s;
    usleep(120 * 1000);
    bala_run_snapshot(&r, &s);
    CHECK(s.imu_ok && !s.base_ok);
    CHECK(!s.failed);
    CHECK(s.s.mode != BALA_RUN && s.s.mode != BALA_ARMING);
    WAIT_UNTIL((bala_run_snapshot(&r, &s), s.base_ok), 6000);
    CHECK(s.imu_ok && s.base_ok);
    CHECK_INT(g_probe_calls, 4);
    CHECK(g_stops >= 1);
    WAIT_UNTIL((bala_run_snapshot(&r, &s), s.s.mode == BALA_RUN), 6000);
    CHECK_INT(s.s.mode, BALA_RUN);
    CHECK(!s.failed);
    bala_run_stop(&r);
    bala_run_free(&r);
}

static void test_an_imu_that_does_not_answer_is_reopened_until_it_does(void)
{
    reset(CAL_OK);
    g_imu_open_fails = 2;
    bala_conf_t conf = bala_conf_default();
    conf.retry_ms = 200;
    bala_hw_t hw;
    memset(&hw, 0, sizeof(hw));
    bala_run_t r;
    CHECK_INT(bala_run_start(&r, &hw, &conf), 0);
    bala_run_snap_t s;
    usleep(100 * 1000);
    bala_run_snapshot(&r, &s);
    CHECK(!s.imu_ok);
    CHECK_INT(g_calib_calls, 0);
    WAIT_UNTIL((bala_run_snapshot(&r, &s), s.imu_ok), 6000);
    CHECK(s.imu_ok && s.base_ok);
    CHECK_INT(g_imu_open_calls, 3);
    CHECK(g_calib_calls >= 1);
    CHECK(!s.failed);
    bala_run_stop(&r);
    bala_run_free(&r);
}

static void test_a_base_that_falls_asleep_mid_run_is_a_fall_and_comes_back(void)
{
    reset(CAL_OK);
    bala_conf_t conf = bala_conf_default();
    conf.retry_ms = 200;
    bala_hw_t hw;
    memset(&hw, 0, sizeof(hw));
    bala_run_t r;
    CHECK_INT(bala_run_start(&r, &hw, &conf), 0);
    bala_run_set_enabled(&r, true);
    bala_run_snap_t s;
    WAIT_UNTIL((bala_run_snapshot(&r, &s), s.s.mode == BALA_RUN), 6000);
    CHECK_INT(s.s.mode, BALA_RUN);
    g_base_down = 1;
    WAIT_UNTIL((bala_run_snapshot(&r, &s), s.s.mode == BALA_FALLEN), 4000);
    CHECK(!s.base_ok);
    CHECK_INT(s.s.mode, BALA_FALLEN);
    CHECK(!s.failed);
    g_base_down = 0;
    WAIT_UNTIL((bala_run_snapshot(&r, &s), s.base_ok && s.s.mode == BALA_RUN), 8000);
    CHECK(s.base_ok);
    CHECK_INT(s.s.mode, BALA_RUN);
    bala_run_stop(&r);
    bala_run_free(&r);
}

/* An IMU that stops answering for less than i2c_fail periods is no fall: the wheels are let go meanwhile, and the
 * base is not read, so its counts wait for the period that can use them. */
static void test_a_short_gap_lets_the_wheels_go_and_balancing_goes_on(void)
{
    reset(CAL_OK);
    g_accel_y = -9.80665f * 0.06f;
    bala_conf_t conf = bala_conf_default();
    conf.i2c_fail_max = 20;
    bala_hw_t hw;
    memset(&hw, 0, sizeof(hw));
    bala_run_t r;
    CHECK_INT(bala_run_start(&r, &hw, &conf), 0);
    bala_run_set_enabled(&r, true);
    bala_run_snap_t s;
    settle(&r, &s, running);
    usleep(100 * 1000);
    CHECK(g_last_m0 != 0);
    __atomic_store_n(&g_imu_fail, 1, __ATOMIC_RELEASE);
    long t0 = mono_ms();
    int reads = __atomic_load_n(&g_count_reads, __ATOMIC_ACQUIRE);
    WAIT_UNTIL(g_last_m0 == 0 || mono_ms() - t0 > 150, 4000);
    CHECK(mono_ms() - t0 <= 100);
    CHECK_INT(g_last_m0, 0);
    CHECK(__atomic_load_n(&g_count_reads, __ATOMIC_ACQUIRE) - reads <= 1);
    __atomic_store_n(&g_imu_fail, 0, __ATOMIC_RELEASE);
    WAIT_UNTIL(g_last_m0 != 0, 4000);
    bala_run_snapshot(&r, &s);
    CHECK_INT(s.s.mode, BALA_RUN);
    CHECK(g_last_m0 != 0);
    bala_run_stop(&r);
    bala_run_free(&r);
}

static int attempts_in_a_second(bala_run_t *r, int base_down)
{
    bala_run_snap_t s;
    WAIT_UNTIL((bala_run_snapshot(r, &s), s.s.mode == BALA_RUN), 6000);
    g_base_down = base_down;
    WAIT_UNTIL((bala_run_snapshot(r, &s), !s.base_ok), 4000);
    CHECK(!s.base_ok);
    pthread_mutex_lock(&g_mu);
    int before = g_set_attempts;
    pthread_mutex_unlock(&g_mu);
    usleep(1000 * 1000);
    pthread_mutex_lock(&g_mu);
    int attempts = g_set_attempts - before;
    pthread_mutex_unlock(&g_mu);
    return attempts;
}

/* A base that stops answering may still hold its last command: while the bus answers in time (reads fail, the write lands)
 * the zero goes out at every period, not once per retry_ms. */
static void test_a_silent_base_gets_a_zero_at_every_period(void)
{
    reset(CAL_OK);
    bala_conf_t conf = bala_conf_default();
    conf.retry_ms = 10000;
    conf.keepalive_ms = 0;
    bala_hw_t hw;
    memset(&hw, 0, sizeof(hw));
    bala_run_t r;
    CHECK_INT(bala_run_start(&r, &hw, &conf), 0);
    bala_run_set_enabled(&r, true);
    CHECK(attempts_in_a_second(&r, 2) >= 60);
    bala_run_stop(&r);
    bala_run_free(&r);
}

/* A write that fails blocks for one I2C time-out: after it the zero waits 50 ms, so a dead bus is tried at most 20 times a
 * second, and still tried. */
static void test_a_dead_bus_gets_a_zero_every_50_ms_not_every_period(void)
{
    reset(CAL_OK);
    bala_conf_t conf = bala_conf_default();
    conf.retry_ms = 10000;
    conf.keepalive_ms = 0;
    bala_hw_t hw;
    memset(&hw, 0, sizeof(hw));
    bala_run_t r;
    CHECK_INT(bala_run_start(&r, &hw, &conf), 0);
    bala_run_set_enabled(&r, true);
    int n = attempts_in_a_second(&r, 1);
    CHECK(n >= 10);
    CHECK(n <= 24);
    bala_run_stop(&r);
    bala_run_free(&r);
}

/* max_run_s counts the time spent balancing over every arming of the run; once it is used up the run never arms again. */
static void test_the_limit_counts_every_arming_and_ends_the_run_for_good(void)
{
    reset(CAL_OK);
    bala_conf_t conf = bala_conf_default();
    conf.retry_ms = 200;
    conf.max_run_s = 2;
    bala_hw_t hw;
    memset(&hw, 0, sizeof(hw));
    bala_run_t r;
    CHECK_INT(bala_run_start(&r, &hw, &conf), 0);
    bala_run_set_enabled(&r, true);
    bala_run_snap_t s;
    WAIT_UNTIL((bala_run_snapshot(&r, &s), s.s.mode == BALA_RUN && s.on_ms >= 700), 8000);
    CHECK(!s.limit_hit);
    g_base_down = 1;
    WAIT_UNTIL((bala_run_snapshot(&r, &s), s.s.mode == BALA_FALLEN), 4000);
    CHECK_INT(s.s.mode, BALA_FALLEN);
    CHECK(!s.limit_hit);
    CHECK(s.on_ms < 2000);
    uint32_t first = s.on_ms;
    g_base_down = 0;
    WAIT_UNTIL((bala_run_snapshot(&r, &s), s.limit_hit), 12000);
    CHECK(s.limit_hit);
    CHECK(s.on_ms >= 2000);
    CHECK(s.on_ms > first);
    CHECK(!s.s.motors_on);
    pthread_mutex_lock(&g_mu);
    int writes = g_nonzero_writes;
    pthread_mutex_unlock(&g_mu);
    bala_run_set_enabled(&r, true);
    usleep(2500 * 1000);
    bala_run_snapshot(&r, &s);
    CHECK(s.s.mode != BALA_RUN && s.s.mode != BALA_ARMING);
    CHECK(!s.s.motors_on);
    pthread_mutex_lock(&g_mu);
    CHECK_INT(g_nonzero_writes, writes);
    pthread_mutex_unlock(&g_mu);
    bala_run_stop(&r);
    bala_run_free(&r);
}

/* With no settings file: a robot that fell over balances again once it is stood up and still, with nothing pressed. */
static void test_a_fresh_robot_rearms_when_it_is_stood_up(void)
{
    reset(CAL_OK);
    bala_conf_t conf = bala_conf_default();
    bala_hw_t hw;
    memset(&hw, 0, sizeof(hw));
    bala_run_t r;
    CHECK_INT(bala_run_start(&r, &hw, &conf), 0);
    bala_run_set_enabled(&r, true);
    bala_run_snap_t s;
    for (int fall = 0; fall < 2; fall++) {
        WAIT_UNTIL((bala_run_snapshot(&r, &s), s.s.mode == BALA_RUN), 12000);
        CHECK_INT(s.s.mode, BALA_RUN);
        g_accel_y = 9.6f;                    /* on its side */
        g_accel_z = 2.0f;
        WAIT_UNTIL((bala_run_snapshot(&r, &s), s.s.mode == BALA_FALLEN), 8000);
        CHECK_INT(s.s.mode, BALA_FALLEN);
        CHECK(s.s.motors_on);
        g_accel_y = 0.0f;
        g_accel_z = 9.80665f;
    }
    WAIT_UNTIL((bala_run_snapshot(&r, &s), s.s.mode == BALA_RUN), 12000);
    CHECK_INT(s.s.mode, BALA_RUN);
    CHECK(!s.limit_hit);
    bala_run_stop(&r);
    bala_run_free(&r);
}

/* rearm = 0: the first fall takes the motors off for good. A robot stood up and held calm for longer than arm_time gets
 * no frame but zero; with the default it arms again. */
static void test_no_rearm_after_a_fall_when_rearm_is_0(void)
{
    for (int rearm = 0; rearm < 2; rearm++) {
        reset(CAL_OK);
        bala_conf_t conf = bala_conf_default();
        conf.retry_ms = 200;
        conf.arm_time_ms = 500;
        CHECK_INT(bala_conf_parse(&conf, rearm ? "rearm = 1\n" : "rearm = 0\n"), 0);
        bala_hw_t hw;
        memset(&hw, 0, sizeof(hw));
        bala_run_t r;
        CHECK_INT(bala_run_start(&r, &hw, &conf), 0);
        bala_run_set_enabled(&r, true);
        bala_run_snap_t s;
        WAIT_UNTIL((bala_run_snapshot(&r, &s), s.s.mode == BALA_RUN), 8000);
        g_base_down = 1;
        WAIT_UNTIL((bala_run_snapshot(&r, &s), s.s.mode == BALA_FALLEN), 4000);
        CHECK_INT(s.s.mode, BALA_FALLEN);
        g_base_down = 0;
        pthread_mutex_lock(&g_mu);
        int writes = g_nonzero_writes;
        pthread_mutex_unlock(&g_mu);
        if (rearm) {
            WAIT_UNTIL((bala_run_snapshot(&r, &s), s.s.mode == BALA_RUN), 8000);
            CHECK_INT(s.s.mode, BALA_RUN);
        } else {
            usleep(2500 * 1000);
            bala_run_set_enabled(&r, true);
            usleep(2500 * 1000);
            bala_run_snapshot(&r, &s);
            CHECK(s.s.mode != BALA_RUN && s.s.mode != BALA_ARMING);
            CHECK(!s.s.motors_on);
            pthread_mutex_lock(&g_mu);
            CHECK_INT(g_nonzero_writes, writes);
            pthread_mutex_unlock(&g_mu);
        }
        bala_run_stop(&r);
        bala_run_free(&r);
    }
}

/* The capture runs in the control thread with the motors off. */
static void test_a_capture_with_the_motors_off_sets_the_result(void)
{
    reset(CAL_OK);
    g_accel_y = 9.80665f * 0.0523f;   /* about 3 degrees of lean */
    g_accel_z = 9.80665f;
    bala_conf_t conf = bala_conf_default();
    conf.capture_time_ms = 500;
    bala_hw_t hw;
    memset(&hw, 0, sizeof(hw));
    bala_run_t r;
    CHECK_INT(bala_run_start(&r, &hw, &conf), 0);
    usleep(4500 * 1000);
    bala_run_capture(&r);
    usleep(1000 * 1000);
    bala_run_snap_t s;
    bala_run_snapshot(&r, &s);
    CHECK_INT(s.cap, BALA_CAP_OK);
    CHECK(s.cap_deg < -2.4f && s.cap_deg > -3.6f);
    CHECK(s.user_trim_deg < -2.4f && s.user_trim_deg > -3.6f);
    bala_run_stop(&r);
    bala_run_free(&r);
}

int main(void)
{
    struct timespec t;
    __real_clock_gettime(CLOCK_MONOTONIC, &t);
    g_virtual_ns = ts_ns(&t);
    test_cfg_reports_a_failed_solve();
    test_percent_keys_scale_each_term_of_the_solved_gains();
    test_the_defaults_are_the_settings_that_stood();
    test_settings_and_remote_requests_never_start_the_motors();
    test_a_failed_solve_never_arms_and_keeps_the_motors_at_zero();
    test_the_same_setup_with_solved_gains_does_arm();
    test_remote_commands_leave_the_enabled_flag_alone();
    test_stop_during_calibration_samples();
    test_stop_during_the_retry_pause();
    test_a_robot_that_keeps_moving_only_delays_the_start();
    test_a_sensor_error_at_calibration_is_retried_not_fatal();
    test_no_memory_for_the_recorder_refuses_to_start();
    test_the_ring_is_one_allocation_within_the_pool_bound_freed_by_the_owner();
    test_every_period_is_recorded_and_the_loop_never_waits_on_the_reader();
    test_keepalive_writes_in_idle_and_in_fallen();
    test_keepalive_continues_while_the_gyro_is_calibrating();
    test_a_zero_keepalive_period_writes_nothing_while_still();
    test_the_boost_keep_on_runs_at_its_period_and_is_put_back_at_exit();
    test_the_power_chip_is_left_alone_while_balancing();
    test_a_keep_on_the_person_already_had_is_left_alone();
    test_each_keep_alive_candidate_is_off_when_its_key_is_off();
    test_a_hand_held_swing_is_accepted_on_the_fourth_try();
    test_a_swing_above_the_hand_limit_retries_and_never_fails();
    test_a_sleeping_base_is_retried_until_it_answers_then_rearms();
    test_an_imu_that_does_not_answer_is_reopened_until_it_does();
    test_a_base_that_falls_asleep_mid_run_is_a_fall_and_comes_back();
    test_a_short_gap_lets_the_wheels_go_and_balancing_goes_on();
    test_a_silent_base_gets_a_zero_at_every_period();
    test_a_dead_bus_gets_a_zero_every_50_ms_not_every_period();
    test_the_limit_counts_every_arming_and_ends_the_run_for_good();
    test_a_fresh_robot_rearms_when_it_is_stood_up();
    test_no_rearm_after_a_fall_when_rearm_is_0();
    test_a_capture_with_the_motors_off_sets_the_result();
    return t_report("test_bala_run");
}
