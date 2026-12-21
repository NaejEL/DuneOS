/*
 * test_bala_run.c — the control thread (apps/user/bala/bala_run.c) over stubbed sensors and
 * a stubbed base: a gain solve that fails keeps the motors at zero, and a stop request
 * during the gyro calibration or its retry pauses ends the thread at once with the base
 * zeroed.
 */
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "bala_run.h"
#include "duneos/imu.h"
#include "duneos/m5bala.h"
#include "tassert.h"

extern int usleep(unsigned int useconds);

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
    usleep(1700 * 1000);
    bala_run_snap_t s;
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
    usleep(1700 * 1000);
    bala_run_snap_t s;
    bala_run_snapshot(&r, &s);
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
    usleep(1700 * 1000);
    bala_run_snap_t s;
    bala_run_snapshot(&r, &s);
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
    usleep(800 * 1000);
    bala_run_snapshot(&r, &s);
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
    usleep(120 * 1000);
    CHECK(g_calib_running);
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    bala_run_stop(&r);
    clock_gettime(CLOCK_MONOTONIC, &t1);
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
    usleep(60 * 1000);
    CHECK_INT(g_calib_calls, 1);
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    bala_run_stop(&r);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    CHECK(elapsed_ms(&t0, &t1) < 150);
    CHECK_INT(g_calib_calls, 1);
    CHECK(g_stops >= 1);
    bala_run_snap_t s;
    bala_run_snapshot(&r, &s);
    CHECK(!s.failed);
}

static void test_a_refused_calibration_waits_for_a_retry_instead_of_ending(void)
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
        if (s.calib_failed) break;
    }
    CHECK(s.calib_failed);
    CHECK(!s.failed);
    int tries = g_calib_calls;
    usleep(100 * 1000);
    CHECK_INT(g_calib_calls, tries);
    g_calib_mode = CAL_OK;
    bala_run_calib_retry(&r);
    for (int i = 0; i < 20; i++) {
        usleep(50 * 1000);
        bala_run_snapshot(&r, &s);
        if (!s.calib_failed) break;
    }
    CHECK(!s.calib_failed);
    CHECK(!s.failed);
    CHECK_INT(g_calib_calls, tries + 1);
    bala_run_stop(&r);
    CHECK(g_stops >= 1);
}

static void test_stop_while_waiting_for_a_retry(void)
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
        if (s.calib_failed) break;
    }
    CHECK(s.calib_failed);
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    bala_run_stop(&r);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    CHECK(elapsed_ms(&t0, &t1) < 150);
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
    test_cfg_reports_a_failed_solve();
    test_a_failed_solve_never_arms_and_keeps_the_motors_at_zero();
    test_the_same_setup_with_solved_gains_does_arm();
    test_remote_commands_leave_the_enabled_flag_alone();
    test_stop_during_calibration_samples();
    test_stop_during_the_retry_pause();
    test_a_refused_calibration_waits_for_a_retry_instead_of_ending();
    test_stop_while_waiting_for_a_retry();
    test_no_memory_for_the_recorder_refuses_to_start();
    test_the_recorder_is_one_allocation_freed_at_stop();
    return t_report("test_bala_run");
}
