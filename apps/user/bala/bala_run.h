#pragma once

/*
 * The control thread and the state it shares with the interface. The thread owns the
 * robot's I2C traffic: it reads the IMU and the base, runs the controller at the
 * configured rate and writes the motors. It makes no display, file or formatting call;
 * the interface reads a snapshot copied under a mutex held for that copy alone, and drains
 * the run recording from a ring the thread pushes to without waiting.
 *
 * A base or an IMU that stops answering is not an exit: the motors stay at 0, the snapshot says
 * which one is missing and the thread tries again every retry_ms until it answers.
 *
 * Every way out of the thread ends with the motors zeroed. The motors-enabled flag is
 * set only from the interface (a person at the device).
 */

#include <errno.h>
#include <pthread.h>
#include <stdbool.h>

#include "bala_cmd.h"
#include "bala_conf.h"
#include "bala_ctrl.h"
#include "bala_hw.h"
#include "bala_log.h"
#include "bala_rec.h"

typedef struct {
    bala_snap_t   s;
    bala_trick_reason_t trick_reason;
    bool          trick_running;
    bool          failed;         /* never set: the thread no longer ends on its own */
    const char   *fail_reason;
    bool          imu_ok;         /* the IMU answered at the last try */
    bool          base_ok;        /* the base answered at the last try */
    bool          gains_failed;   /* the gains did not solve: the motors stay at 0 */
    bool          learn_trim;
    float         user_trim_deg, learned_trim_deg;
    int           gain_pct;      /* the balance gain scale in use, percent (the conf's gain) */
    bala_trick_id_t trick_id;     /* the running trick, NONE when idle */
    float         cmd_speed, cmd_turn;   /* the arbitrated, slewed command the controller was fed, -1..1 */
    float         ref_speed, ref_turn;   /* the controller's references over v_cmd_max and w_cmd_max, -1..1 */
    float         arm_frac;              /* 0..1: the arming timer over its duration, 0 outside ARMING */
    bala_cap_t    cap;                   /* the balance-point capture */
    float         cap_deg;               /* the lean it captured, valid while cap == BALA_CAP_OK */
    bool          limit_hit;             /* max_run_s of balancing is used up: the motors are off for good in this run */
    uint32_t      on_ms;                 /* milliseconds spent balancing, all armings together */
} bala_run_snap_t;

typedef struct {
    pthread_mutex_t mu;
    pthread_t       thread;
    bool            started;
    bala_hw_t      *hw;
    bala_conf_t     conf;
    bala_weights_t  weights;      /* a test's LQR weights, used when weights_set */
    bool            weights_set;
    bala_ctrl_cfg_t cfg;          /* the controller's config, from conf, solved at start */
    int             cfg_rc;       /* bala_run_cfg's result: the controller never arms when not 0 */

    /* written by the interface under mu, read by the thread */
    bool       stop;
    bool       motors_enabled;
    bool       capture_req;
    int        trim_steps;
    int        learn_req;         /* 0 none, 1 on, -1 off */
    bala_cmd_t cmd;

    /* written by the thread under mu, read by the interface */
    bala_run_snap_t snap;

    /* the run recording's ring: one allocation from the app's pool made by bala_run_start, pushed by
     * the thread, drained by the interface, freed by bala_run_stop */
    bala_ring_t ring;

    uint32_t wr_ms;               /* the last write to the base; the thread's only */
    uint32_t ip_ms;               /* the last keep-on check of the power chip; the thread's only */
    bool     ip_restore;          /* the thread set the keep-on bit, and puts it back at its end */
} bala_run_t;

/* Starts the thread. 0 or -errno. BALA_RUN_ERR_REC when the recording's ring cannot be
 * allocated, in which case no thread runs: the controller never arms without its recorder.
 * Any other -errno (-ENOMEM included) is the mutex or the thread failing. */
#define BALA_RUN_ERR_REC (-ENOBUFS)
int  bala_run_start(bala_run_t *r, bala_hw_t *hw, const bala_conf_t *conf);

/* Asks the thread to end and joins it; its last act is the zero frame. */
void bala_run_stop(bala_run_t *r);
/* Gives the ring back, once the recording has drained it (after bala_run_stop). */
void bala_run_free(bala_run_t *r);

void bala_run_snapshot(bala_run_t *r, bala_run_snap_t *out);
void bala_run_set_enabled(bala_run_t *r, bool on);
void bala_run_post(bala_run_t *r, bala_src_t src, float speed, float turn);
/* A trick requested by `src`: it is aborted when that source goes silent. */
void bala_run_trick_src(bala_run_t *r, bala_src_t src, bala_trick_id_t id);
void bala_run_trim_step(bala_run_t *r, int steps);
void bala_run_set_learn(bala_run_t *r, bool on);
/* Averages the lean over capture_time with the motors off; the result is snap.cap. */
void bala_run_capture(bala_run_t *r);

/* The recording's ring, valid between bala_run_start and bala_run_free. */
bala_ring_t *bala_run_ring(bala_run_t *r);

/* `bala_run_start` with other LQR weights than the default ones. */
int  bala_run_start_weights(bala_run_t *r, bala_hw_t *hw, const bala_conf_t *conf,
                            const bala_weights_t *weights);

/* The config the controller runs with, from the file, in *out. The gains are the solution for
 * conf->rate_hz and the weights (the default ones when NULL). 0, or the solver's -errno: the
 * controller then must not arm, and *out holds a config that is not safe to balance with. */
int bala_run_cfg(const bala_conf_t *conf, const bala_weights_t *weights, bala_ctrl_cfg_t *out);
