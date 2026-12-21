#pragma once

/*
 * The control thread and the state it shares with the interface. The thread owns the
 * robot's I2C traffic: it reads the IMU and the base, runs the controller at the
 * configured rate and writes the motors. It makes no display, file or formatting call;
 * the interface reads a snapshot copied under a mutex held for that copy alone.
 *
 * Every way out of the thread ends with the motors zeroed. The motors-enabled flag is
 * set only from the interface (a person at the device) and starts false.
 */

#include <errno.h>
#include <pthread.h>
#include <stdbool.h>

#include "bala_cmd.h"
#include "bala_conf.h"
#include "bala_ctrl.h"
#include "bala_hw.h"
#include "bala_log.h"
#include "bala_loopstat.h"

typedef struct {
    int pwm_dead;                 /* smallest PWM that moved the wheels, 0 when none did */
    int cps[3];                   /* counts per second at 40, 70 and 100 PWM */
    bool done;
} bala_wheel_result_t;

typedef struct {
    bala_snap_t   s;
    bala_trick_reason_t trick_reason;
    bool          trick_running;
    bool          rec_ready;      /* the fault recorder holds a run to write */
    bool          calib_failed;   /* every calibration try was refused; the thread waits for a retry */
    bool          failed;         /* the thread ended on its own; see fail_reason */
    const char   *fail_reason;
    bool          wheel_busy;
    bool          gains_failed;   /* the gains did not solve: the motors stay at 0 */
    bala_wheel_result_t wheel;
    bool          learn_trim;
    float         user_trim_deg, learned_trim_deg;
    bala_trick_id_t trick_id;     /* the running trick, NONE when idle */
    float         cmd_speed, cmd_turn;   /* the arbitrated, slewed command the controller was fed, -1..1 */
    float         ref_speed, ref_turn;   /* the controller's references over v_cmd_max and w_cmd_max, -1..1 */
    float         arm_frac;              /* 0..1: the arming timer over its duration, 0 outside ARMING */
} bala_run_snap_t;

typedef struct {
    pthread_mutex_t mu;
    pthread_t       thread;
    bool            started;
    bala_hw_t      *hw;
    bala_conf_t     conf;
    bala_weights_t  weights;      /* a test's LQR weights, used when weights_set */
    bool            weights_set;

    /* written by the interface under mu, read by the thread */
    bool       stop;
    bool       motors_enabled;
    bool       wheel_req;
    int        trim_steps;
    int        learn_req;         /* 0 none, 1 on, -1 off */
    bool       rec_ack;
    bool       calib_retry;       /* measure the gyro again after a refusal */
    bala_cmd_t cmd;

    /* written by the thread under mu, read by the interface */
    bala_run_snap_t snap;

    /* one allocation from the app's pool made by bala_run_start, owned by the thread, handed to
     * the interface while rec_ready, freed by bala_run_stop */
    bala_rec_t *rec;

    /* owned by the thread while it runs, read after the join */
    bala_loopstat_t loop;
    uint32_t        loop_overruns;
} bala_run_t;

/* Starts the thread. 0 or -errno. BALA_RUN_ERR_REC when the recorder's ring (BALA_REC_BYTES)
 * cannot be allocated, in which case no thread runs: the controller never arms without its
 * recorder. Any other -errno (-ENOMEM included) is the mutex or the thread failing. */
#define BALA_RUN_ERR_REC (-ENOBUFS)
int  bala_run_start(bala_run_t *r, bala_hw_t *hw, const bala_conf_t *conf);

/* The worst case of each loop phase over the run, as the line bala logs at stop. Valid after
 * bala_run_stop. */
int bala_run_loop_line(const bala_run_t *r, char *out, size_t cap);

/* Asks for another gyro calibration after snap.calib_failed. */
void bala_run_calib_retry(bala_run_t *r);

/* Asks the thread to end and joins it; its last act is the zero frame. */
void bala_run_stop(bala_run_t *r);

void bala_run_snapshot(bala_run_t *r, bala_run_snap_t *out);
void bala_run_set_enabled(bala_run_t *r, bool on);
void bala_run_post(bala_run_t *r, bala_src_t src, float speed, float turn);
void bala_run_trick(bala_run_t *r, bala_trick_id_t id);
/* A trick requested by `src`: it is aborted when that source goes silent. */
void bala_run_trick_src(bala_run_t *r, bala_src_t src, bala_trick_id_t id);
void bala_run_trim_step(bala_run_t *r, int steps);
void bala_run_set_learn(bala_run_t *r, bool on);
void bala_run_wheel_test(bala_run_t *r);

/* The interface has written the recorder out. */
void bala_run_rec_done(bala_run_t *r);
/* NULL once bala_run_stop has freed it. */
const bala_rec_t *bala_run_rec(const bala_run_t *r);

/* `bala_run_start` with other LQR weights than the default ones. */
int  bala_run_start_weights(bala_run_t *r, bala_hw_t *hw, const bala_conf_t *conf,
                            const bala_weights_t *weights);

/* The config the controller runs with, from the file, in *out. The gains are the solution for
 * conf->rate_hz and the weights (the default ones when NULL). 0, or the solver's -errno: the
 * controller then must not arm, and *out holds a config that is not safe to balance with. */
int bala_run_cfg(const bala_conf_t *conf, const bala_weights_t *weights, bala_ctrl_cfg_t *out);
