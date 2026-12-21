#pragma once

/*
 * Telemetry text, pure: the one-line state published to /tmp/bala.txt and the
 * fault recorder, a fixed ring of the last samples kept in memory and dumped as CSV
 * once the motors are at zero after a fall or a fault. Fixed-point formatting only,
 * no float conversion in snprintf. The fixed memory is BALA_REC_BYTES.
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

#define BALA_REC_N       400
#define BALA_REC_MIN_S   2

typedef struct {
    int16_t  tilt_cdeg, rate_cdps, pos_mm, vel_mmps, out_l_milli, out_r_milli;
    uint16_t dt_us;
    uint8_t  mode, flags;
} bala_rec_sample_t;

typedef struct {
    bala_rec_sample_t s[BALA_REC_N];
    unsigned head, count;
} bala_rec_t;

#define BALA_REC_BYTES ((unsigned)sizeof(bala_rec_t))

void bala_rec_init(bala_rec_t *r);
void bala_rec_push(bala_rec_t *r, const bala_snap_t *s);

/* Samples held, at most BALA_REC_N. */
unsigned bala_rec_count(const bala_rec_t *r);

/* CSV header, then row i counted from the oldest. Length, or -ENOSPC / -EINVAL. */
int bala_rec_csv_header(char *buf, size_t n);
int bala_rec_csv_row(const bala_rec_t *r, unsigned i, char *buf, size_t n);

/* A path for the n-th record: "/sd/bala/fault-<n>.csv". */
int bala_rec_path(unsigned n, char *buf, size_t n_buf);
