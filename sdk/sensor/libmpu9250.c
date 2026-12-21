/*
 * libmpu9250 — IMU backend for the InvenSense MPU6050 / MPU6500 / MPU9250 register map
 * (the M5Stack Core's MPU9250 at 0x68). Registers as in the MPU-9250 register map
 * (RM-MPU-9250A-00): accelerometer, temperature and gyro are one 14-byte
 * big-endian burst from 0x3B.
 */

#include "duneos/imu.h"
#include "duneos/smbus.h"

#include <errno.h>
#include <unistd.h>

/* PicoLibc hides usleep() by default; the kernel exports it. */
extern int usleep(unsigned int useconds);

#define REG_SMPLRT_DIV    0x19
#define REG_CONFIG        0x1A
#define REG_GYRO_CONFIG   0x1B
#define REG_ACCEL_CONFIG  0x1C
#define REG_ACCEL_CONFIG2 0x1D
#define REG_ACCEL_XOUT_H  0x3B
#define REG_PWR_MGMT_1    0x6B
#define REG_WHO_AM_I      0x75

#define PWR_MGMT_1_PLL    0x01   /* awake, clock = gyro X PLL */
#define BURST_LEN         14

#define STANDARD_GRAVITY  9.80665f
#define DEG_TO_RAD        0.017453292519943295f

static int dlpf_cfg(uint8_t hz)
{
    switch (hz) {
    case 184: return 1;
    case 92:  return 2;
    case 41:  return 3;
    case 20:  return 4;
    case 10:  return 5;
    case 5:   return 6;
    default:  return -1;
    }
}

static int accel_fs(uint8_t g)
{
    switch (g) {
    case 2:  return 0;
    case 4:  return 1;
    case 8:  return 2;
    case 16: return 3;
    default: return -1;
    }
}

static int gyro_fs(uint16_t dps)
{
    switch (dps) {
    case 250:  return 0;
    case 500:  return 1;
    case 1000: return 2;
    case 2000: return 3;
    default:   return -1;
    }
}

static int who_ok(uint8_t who)
{
    return who == 0x71 || who == 0x73 || who == 0x70 || who == 0x68;
}

static int mpu_init(imu_t *d, const imu_config_t *cfg)
{
    int dlpf = dlpf_cfg(cfg->dlpf_hz);
    int afs = accel_fs(cfg->accel_g);
    int gfs = gyro_fs(cfg->gyro_dps);
    if (dlpf < 0 || afs < 0 || gfs < 0) return -EINVAL;

    int who = smbus_read_byte_data(d->fd, d->addr, REG_WHO_AM_I);
    if (who < 0) return who;
    d->who = (uint8_t)who;
    if (!who_ok(d->who)) return -ENODEV;

    int rc = smbus_write_byte_data(d->fd, d->addr, REG_PWR_MGMT_1, PWR_MGMT_1_PLL);
    if (rc < 0) return rc;
    usleep(10000);   /* the clock settles */
    /* The internal rate is 1 kHz with the DLPF on: divider 0 keeps it. */
    if ((rc = smbus_write_byte_data(d->fd, d->addr, REG_SMPLRT_DIV, 0)) < 0) return rc;
    if ((rc = smbus_write_byte_data(d->fd, d->addr, REG_CONFIG, (uint8_t)dlpf)) < 0) return rc;
    if ((rc = smbus_write_byte_data(d->fd, d->addr, REG_GYRO_CONFIG,
                                    (uint8_t)(gfs << 3))) < 0) return rc;
    if ((rc = smbus_write_byte_data(d->fd, d->addr, REG_ACCEL_CONFIG,
                                    (uint8_t)(afs << 3))) < 0) return rc;
    /* Accelerometer DLPF (MPU6500/9250); an MPU6050 has no such register and ignores it. */
    if ((rc = smbus_write_byte_data(d->fd, d->addr, REG_ACCEL_CONFIG2, (uint8_t)dlpf)) < 0)
        return rc;

    d->accel_scale = (float)cfg->accel_g * STANDARD_GRAVITY / 32768.0f;
    d->gyro_scale = (float)cfg->gyro_dps * DEG_TO_RAD / 32768.0f;
    return 0;
}

static int16_t be16(const uint8_t *p)
{
    return (int16_t)(((unsigned)p[0] << 8) | p[1]);
}

static int mpu_read(imu_t *d, float accel[3], float gyro[3], float *temp_c)
{
    uint8_t b[BURST_LEN];
    int n = smbus_read_i2c_block(d->fd, d->addr, REG_ACCEL_XOUT_H, b, BURST_LEN);
    if (n < 0) return n;
    if (n != BURST_LEN) return -EIO;
    for (int i = 0; i < 3; i++) {
        accel[i] = (float)be16(b + 2 * i) * d->accel_scale;
        gyro[i] = (float)be16(b + 8 + 2 * i) * d->gyro_scale;
    }
    /* MPU-9250: degrees C = raw / 333.87 + 21 (an MPU6050 uses 340 and 36.53). */
    *temp_c = (float)be16(b + 6) / 333.87f + 21.0f;
    return 0;
}

const imu_backend_ops_t duneos_imu_ops = { .init = mpu_init, .read = mpu_read };
