#pragma once

/*
 * The robot's hardware on the one I2C bus: the IMU and the M5Bala base. Device glue,
 * not host-tested; the logic it feeds is. The zero frame is the first thing written to
 * the base once its bus is open.
 */

#include "bala_cli.h"
#include "duneos/imu.h"

typedef struct {
    int   base_fd;
    imu_t imu;
    bool  imu_open;
} bala_hw_t;

#define BALA_BASE_DEV "/dev/i2c-0"

/* Opens the one bus the IMU and the base share and nothing else: the control thread opens the IMU
 * and probes the base, and tries again for as long as they are silent. 0 or -ENODEV. */
int  bala_hw_open_bus(bala_hw_t *hw);

/* Opens the base's bus and zeroes its motors first, then opens the IMU (`bala probe`). 0 or -errno:
 * -ENODEV when the IMU did not identify itself, -ENXIO when the base is silent. The base
 * fd is valid on every return but a failed open, so the caller can still zero it. */
int  bala_hw_open(bala_hw_t *hw);
void bala_hw_close(bala_hw_t *hw);

/* The ops of `bala probe`. */
bala_hw_ops_t bala_hw_ops(bala_hw_t *hw);
