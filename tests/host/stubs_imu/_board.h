#pragma once

/* What boardgen emits for a board's `imu:` block without an `axes:` map. */
#define DUNEOS_IMU_DRIVER     "mpu9250"
#define DUNEOS_IMU_I2C_DEV    "/dev/i2c-0"
#define DUNEOS_IMU_ADDR       0x68
