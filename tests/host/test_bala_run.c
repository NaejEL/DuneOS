/*
 * test_bala_run.c — the control thread (apps/user/bala/bala_run.c) over stubbed sensors and
 * a stubbed base: a gain solve that fails keeps the motors at zero, and a stop request
 * during the gyro calibration or its retry pauses ends the thread at once with the base
 * zeroed.
 */
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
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
static int  g_calib_mode;          /* 0 ok at once, 1 -EAGAIN at once, 2 still sampling */
static int  g_calib_running;
static int  g_calib_calls;
static int  g_nonzero_writes, g_stops;
static int  g_last_stop_after_calib;

enum { CAL_OK, CAL_EAGAIN, CAL_BUSY };

int imu_calibrate_gyro_stoppable(imu_t *d, unsigned n, unsigned period_us, float max_p2p_rads,
                                 int (*stop)(void *ctx), void *ctx)
{
    (void)d; (void)period_us; (void)max_p2p_rads;
    g_calib_calls++;
    if (g_calib_mode == CAL_OK) return 0;
    if (g_calib_mode == CAL_EAGAIN) return -EAGAIN;
    g_calib_running = 1;
    for (unsigned k = 0; k < n; k++) {
        if (stop(ctx)) {
            g_calib_running = 0;
            return -ECANCELED;
        }
        usleep(5000);
    }
    g_calib_running = 0;
    return -EAGAIN;
}

int imu_read(imu_t *d, imu_sample_t *out)
{
    (void)d;
    memset(out, 0, sizeof(*out));
    out->accel[2] = 9.80665f;
    return 0;
}

int m5bala_set_motors(int fd, int m0, int m1)
{
    (void)fd;
    pthread_mutex_lock(&g_mu);
    if (m0 != 0 || m1 != 0) g_nonzero_writes++;
    pthread_mutex_unlock(&g_mu);
    return 0;
}

int m5bala_read_counts(int fd, int *e0, int *e1)
{
    (void)fd;
    *e0 = *e1 = 0;
    return 0;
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
    g_nonzero_writes = g_stops = 0;
    g_last_stop_after_calib = 0;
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

static void test_a_calibration_that_never_succeeds_fails_with_a_listed_reason(void)
{
    reset(CAL_EAGAIN);
    bala_conf_t conf = bala_conf_default();
    bala_hw_t hw;
    memset(&hw, 0, sizeof(hw));
    bala_run_t r;
    CHECK_INT(bala_run_start(&r, &hw, &conf), 0);
    bala_run_snap_t s;
    for (int i = 0; i < 40; i++) {
        usleep(100 * 1000);
        bala_run_snapshot(&r, &s);
        if (s.failed) break;
    }
    CHECK(s.failed);
    CHECK(s.fail_reason && !strcmp(s.fail_reason, "start"));
    bala_run_stop(&r);
    CHECK(g_stops >= 1);
}

static void test_no_memory_for_the_recorder_refuses_to_start()
{
    bala_conf_t conf = bala_conf_default();
    bala_hw_t hw;
    memset(&hw, 0, sizeof(hw));
    bala_run_t r;
    int calls_before = g_calib_calls;
    g_fail_malloc_size = BALA_REC_BYTES;
    CHECK_INT(bala_run_start(&r, &hw, &conf), BALA_RUN_ERR_REC);
    CHECK(BALA_RUN_ERR_REC != -ENOMEM);
    g_fail_malloc_size = 0;
    CHECK(!r.started);
    CHECK(bala_run_rec(&r) == NULL);
    usleep(50 * 1000);
    CHECK_INT(g_calib_calls, calls_before);
}

static void test_the_recorder_is_one_allocation_freed_at_stop()
{
    bala_conf_t conf = bala_conf_default();
    bala_hw_t hw;
    memset(&hw, 0, sizeof(hw));
    bala_run_t r;
    CHECK_INT(bala_run_start(&r, &hw, &conf), 0);
    CHECK(bala_run_rec(&r) != NULL);
    CHECK_INT(bala_rec_count(bala_run_rec(&r)), 0);
    bala_run_stop(&r);
    CHECK(bala_run_rec(&r) == NULL);
}

int main(void)
{
    struct timespec t;
    __real_clock_gettime(CLOCK_MONOTONIC, &t);
    g_virtual_ns = ts_ns(&t);
    test_cfg_reports_a_failed_solve();
    test_a_failed_solve_never_arms_and_keeps_the_motors_at_zero();
    test_the_same_setup_with_solved_gains_does_arm();
    test_remote_commands_leave_the_enabled_flag_alone();
    test_stop_during_calibration_samples();
    test_stop_during_the_retry_pause();
    test_a_calibration_that_never_succeeds_fails_with_a_listed_reason();
    test_no_memory_for_the_recorder_refuses_to_start();
    test_the_recorder_is_one_allocation_freed_at_stop();
    return t_report("test_bala_run");
}
