#pragma once

/*
 * The headless entry: `bala probe [--watch <s>] [--timing <n>]`, over a small hardware
 * layer so it can be tested without a robot. It never drives: the only motor write on
 * any path is the zero frame, written first and again before returning. Nothing here
 * can enable the motors.
 */

#include <stdbool.h>
#include <stdint.h>

#include "bala_frame.h"

typedef struct {
    void *ctx;
    int      (*imu_who)(void *ctx, uint8_t *who);                 /* 0 or -errno */
    int      (*imu_read)(void *ctx, float accel[3], float gyro[3]); /* board frame, SI */
    int      (*base_read)(void *ctx, int *e0, int *e1);
    int      (*motors)(void *ctx, int m0, int m1);
    uint32_t (*now_us)(void *ctx);
    void     (*sleep_ms)(void *ctx, unsigned ms);
} bala_hw_ops_t;

typedef void (*bala_out_fn)(void *octx, const char *line);

/* True when argv asks for the probe (argv[1] == "probe"). */
bool bala_cli_is_probe(int argc, char **argv);

/* Runs the probe: 0 on success, 2 for a bad argument, 1 when a sensor is missing. */
int bala_cli_probe(const bala_hw_ops_t *hw, const bala_frame_t *frame, int argc, char **argv,
                   bala_out_fn out, void *octx);
