#pragma once

/*
 * Telemetry text, pure: the one-line state published to /tmp/bala.txt. Fixed-point
 * formatting only, no float conversion in snprintf. The run recording is bala_rec.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bala_ctrl.h"

typedef struct {
    bala_mode_t mode;
    bala_fault_t fault;
    bool  motors_on;
    bool  calibrated;
    float tilt_deg, rate_dps, trim_deg, heading_deg;
    float pos_m, vel_mps;
    float out_l, out_r;           /* -1..1 */
    uint32_t dt_us, dt_max_us, overruns, i2c_err;
    uint8_t  remote;              /* 0 off, 1 wait, 2 on (listening), 3 drive */
    uint32_t rcmd, rrej;          /* remote commands accepted, requests refused */
    const char *led;              /* the state the LED bars show, a constant string; NULL reads "off" */
} bala_snap_t;

/* "mode=RUN motors=on tilt=+01.25 ..." fixed width, NUL-terminated, ending in a newline.
 * Length, or -ENOSPC. */
#define BALA_LOG_LINE_MAX 240
int bala_log_line(const bala_snap_t *s, char *buf, size_t n);

/*
 * The run recording's samples and the ring they are pushed into by the control thread (the writer
 * that drains it is bala_rec). They live here because the control thread is compiled with this file.
 */
#include "bala_conf.h"

typedef struct {
    uint32_t t_ms;
    uint16_t dt_us, gain_pct;
    int16_t  lean_cdeg, rate_cdps, pos_mm, vel_mmps;
    int16_t  u_l, u_r, c_l, c_r;            /* thousandths, before and after the dead-zone lift */
    int16_t  trim_user_cdeg, trim_learned_cdeg;
    int16_t  cmd_speed, cmd_turn;           /* thousandths */
    uint8_t  mode, fault, src, pad;
} bala_rec_sample_t;

#define BALA_REC_POOL_MAX   (6416u + 1024u)   /* the recording's whole allocation from the pool */
#define BALA_REC_ROW_MAX    112
#define BALA_REC_BUF_MIN    (BALA_CONF_TEXT_MAX + 256)
#define BALA_REC_DIR        "/sd/bala"

/* One producer, one consumer, no lock: the producer owns head, the consumer owns tail. */
typedef struct {
    bala_rec_sample_t *s;
    unsigned           cap;
    unsigned           head, tail;          /* free-running counters */
    uint32_t           drops;
} bala_ring_t;

void     bala_ring_init(bala_ring_t *r, bala_rec_sample_t *mem, unsigned cap);
/* Never waits: a full ring drops the sample and counts it. */
void     bala_ring_push(bala_ring_t *r, const bala_rec_sample_t *s);
bool     bala_ring_pop(bala_ring_t *r, bala_rec_sample_t *out);
uint32_t bala_ring_drops(const bala_ring_t *r);

/* The sizes of what the recording takes from the pool for this config. */
size_t   bala_rec_buf_bytes(const bala_conf_t *c);
unsigned bala_rec_ring_samples(const bala_conf_t *c);

/* A sample from the controller's state of this period. */
void bala_rec_sample_fill(bala_rec_sample_t *d, uint32_t t_ms, const bala_ctrl_t *c,
                          const bala_ctrl_out_t *o, uint32_t dt_us, float cmd_speed, float cmd_turn,
                          uint8_t src);
