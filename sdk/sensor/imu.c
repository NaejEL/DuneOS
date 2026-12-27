/*
 * imu.c — the chip-independent half of <duneos/imu.h>: axis map, gyro bias,
 * and the open/close plumbing. The chip backend is lib<imu.type>.c.
 */

#include "duneos/imu.h"
#include "duneos/board.h"

#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <unistd.h>

/* PicoLibc hides usleep() by default; the kernel exports it. */
extern int usleep(unsigned int useconds);

/* { chip axis index, sign } for the board's X, Y and Z, from board.yaml imu.axes. */
#ifndef DUNEOS_IMU_AXES_INIT
#define DUNEOS_IMU_AXES_INIT { { 0, 1 }, { 1, 1 }, { 2, 1 } }
#endif

static const imu_config_t k_default = { .accel_g = 4, .gyro_dps = 500, .dlpf_hz = 92 };

const imu_config_t *imu_default_config(void)
{
    return &k_default;
}

void imu_axis_apply(const int idx[3], const int sign[3], const float chip[3], float out[3])
{
    float t[3];
    for (int i = 0; i < 3; i++) t[i] = sign[i] < 0 ? -chip[idx[i]] : chip[idx[i]];
    for (int i = 0; i < 3; i++) out[i] = t[i];
}

int imu_init_fd(imu_t *d, int fd, uint8_t addr, const imu_config_t *cfg)
{
    if (!d) return -EINVAL;
    d->fd = fd;
    d->addr = addr;
    d->who = 0;
    for (int i = 0; i < 3; i++) d->gyro_bias[i] = 0.0f;
    return duneos_imu_ops.init(d, cfg ? cfg : &k_default);
}

int imu_init_bus(imu_t *d, int fd, const imu_config_t *cfg)
{
    return imu_init_fd(d, fd, DUNEOS_IMU_ADDR, cfg);
}

int imu_open(imu_t *d, const imu_config_t *cfg)
{
    if (!d) return -EINVAL;
    int fd = open(DUNEOS_IMU_I2C_DEV, O_RDWR);
    if (fd < 0) return -ENODEV;
    int rc = imu_init_bus(d, fd, cfg);
    if (rc != 0) {
        close(fd);
        d->fd = -1;
    }
    return rc;
}

void imu_close(imu_t *d)
{
    if (!d) return;
    if (d->fd >= 0) close(d->fd);
    d->fd = -1;
}

static int read_board(imu_t *d, float accel[3], float gyro[3], float *temp_c)
{
    static const int map[3][2] = DUNEOS_IMU_AXES_INIT;
    const int idx[3] = { map[0][0], map[1][0], map[2][0] };
    const int sign[3] = { map[0][1], map[1][1], map[2][1] };
    float ca[3], cg[3], t;
    int rc = duneos_imu_ops.read(d, ca, cg, &t);
    if (rc != 0) return rc;
    imu_axis_apply(idx, sign, ca, accel);
    imu_axis_apply(idx, sign, cg, gyro);
    *temp_c = t;
    return 0;
}

int imu_read(imu_t *d, imu_sample_t *out)
{
    if (!d || !out) return -EINVAL;
    float a[3], g[3], t;
    int rc = read_board(d, a, g, &t);
    if (rc != 0) return rc;
    for (int i = 0; i < 3; i++) {
        out->accel[i] = a[i];
        out->gyro[i] = g[i] - d->gyro_bias[i];
    }
    out->temp_c = t;
    return 0;
}

int imu_calibrate_gyro_stoppable(imu_t *d, unsigned n, unsigned period_us, float max_p2p_rads,
                                 int (*stop)(void *ctx), void *ctx)
{
    if (!d || n == 0) return -EINVAL;
    float sum[3] = { 0, 0, 0 }, lo[3] = { 0, 0, 0 }, hi[3] = { 0, 0, 0 };
    for (unsigned k = 0; k < n; k++) {
        float a[3], g[3], t;
        if (stop && stop(ctx)) return -ECANCELED;
        if (k > 0 && period_us) usleep(period_us);
        int rc = read_board(d, a, g, &t);
        if (rc != 0) return rc;
        for (int i = 0; i < 3; i++) {
            if (k == 0 || g[i] < lo[i]) lo[i] = g[i];
            if (k == 0 || g[i] > hi[i]) hi[i] = g[i];
            sum[i] += g[i];
        }
    }
    for (int i = 0; i < 3; i++)
        if (hi[i] - lo[i] > max_p2p_rads) return -EAGAIN;
    for (int i = 0; i < 3; i++) d->gyro_bias[i] = sum[i] / (float)n;
    return 0;
}

int imu_calibrate_gyro(imu_t *d, unsigned n, unsigned period_us, float max_p2p_rads)
{
    return imu_calibrate_gyro_stoppable(d, n, period_us, max_p2p_rads, NULL, NULL);
}
