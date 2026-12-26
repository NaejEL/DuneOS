#pragma once

/*
 * <duneos/imu.h> — inertial sensor (accelerometer + gyro) on the board's I2C bus.
 *
 * Link $SDK/sensor/imu.c and $SDK/sensor/lib<imu.type>.c (the `imu` capability
 * resolves both), plus $SDK/i2c/smbus.c. The chip backend only turns raw registers
 * into SI values in the chip's own frame; imu.c maps them to the board frame with
 * board.yaml `imu.axes` and subtracts the gyro bias.
 *
 * Units: accel in m/s^2, gyro in rad/s, temperature in degrees C. Board frame:
 * the axes the board's `imu.axes` map names, identity when none is declared.
 * Returns are 0 or -errno; an output is left untouched on error.
 *
 *   imu_t imu;
 *   if (imu_open(&imu, imu_default_config()) != 0) return;
 *   if (imu_calibrate_gyro(&imu, 200, 5000, 0.02f) == -EAGAIN) { ... held still? ... }
 *   imu_sample_t s;
 *   if (imu_read(&imu, &s) == 0) use(s.accel[2], s.gyro[0]);
 *   imu_close(&imu);
 */

#include <stdint.h>

typedef struct {
    uint8_t  accel_g;      /* full scale: 2, 4, 8 or 16 */
    uint16_t gyro_dps;     /* full scale: 250, 500, 1000 or 2000 */
    uint8_t  dlpf_hz;      /* digital low-pass: 5, 10, 20, 41, 92 or 184 */
} imu_config_t;

typedef struct {
    float accel[3];        /* m/s^2, board frame */
    float gyro[3];         /* rad/s, board frame, bias already subtracted */
    float temp_c;
} imu_sample_t;

typedef struct imu {
    int     fd;
    uint8_t addr;
    uint8_t who;           /* WHO_AM_I as read by the last init */
    float   gyro_bias[3];  /* rad/s, board frame; set by imu_calibrate_gyro */
    float   accel_scale;   /* m/s^2 per LSB, set by the backend */
    float   gyro_scale;    /* rad/s per LSB, set by the backend */
} imu_t;

/* A chip backend (lib<type>.c). Both functions work in the chip's frame. */
typedef struct {
    int (*init)(imu_t *d, const imu_config_t *cfg);
    int (*read)(imu_t *d, float accel[3], float gyro[3], float *temp_c);
} imu_backend_ops_t;

extern const imu_backend_ops_t duneos_imu_ops;

/* +-4 g, 500 dps, 92 Hz. */
const imu_config_t *imu_default_config(void);

/* Opens DUNEOS_IMU_I2C_DEV at DUNEOS_IMU_ADDR, then imu_init_fd. cfg NULL = default. */
int  imu_open(imu_t *d, const imu_config_t *cfg);

/* The testable entry: an open i2c-dev fd. -ENODEV when WHO_AM_I is not one this
 * backend knows (d->who holds what was read), -EINVAL for a config value the chip
 * has no setting for. */
int  imu_init_fd(imu_t *d, int fd, uint8_t addr, const imu_config_t *cfg);

/* imu_init_fd at DUNEOS_IMU_ADDR on a bus the caller already holds open (the IMU shares it with
 * another device): it makes no file call, so it may run where a file call may not, and the fd stays
 * the caller's: do not imu_close this imu. */
int  imu_init_bus(imu_t *d, int fd, const imu_config_t *cfg);
void imu_close(imu_t *d);

int  imu_read(imu_t *d, imu_sample_t *out);

/*
 * Mean of n samples (period_us apart) becomes the gyro bias. The robot must be
 * still: when any axis' peak-to-peak exceeds max_p2p_rads, -EAGAIN and the bias is
 * unchanged. -EINVAL for n == 0.
 */
int  imu_calibrate_gyro(imu_t *d, unsigned n, unsigned period_us, float max_p2p_rads);

/* The same, asking stop(ctx) before every sample: a non-zero answer ends it with -ECANCELED and
 * the bias unchanged. For a caller that must be able to leave within a bounded time. */
int  imu_calibrate_gyro_stoppable(imu_t *d, unsigned n, unsigned period_us, float max_p2p_rads,
                                  int (*stop)(void *ctx), void *ctx);

/* The axis map, pure: board axis i takes chip axis idx[i] times sign[i] (+1/-1). */
void imu_axis_apply(const int idx[3], const int sign[3], const float chip[3], float out[3]);
