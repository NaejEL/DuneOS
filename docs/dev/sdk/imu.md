# IMU (accelerometer and gyro)

`<duneos/imu.h>` reads a board's inertial sensor in SI units and in the board's own
axes. It is a userspace library over I2C, like the [battery gauges](sensors-battery.md):
the kernel does not read the chip, an app does.

## Linking

Declare the capability and list the SMBus helper:

```yaml
capabilities:
  - imu
sources:
  - $SDK/i2c/smbus.c
```

The `imu` capability needs an `imu:` block in the board's `board.yaml` and resolves to
`$SDK/sensor/imu.c` (the chip-independent half) plus `$SDK/sensor/lib<type>.c`, the
backend for `imu.type`. Today that is `libmpu9250.c`, which drives the InvenSense
MPU6050, MPU6500 and MPU9250 register map (WHO_AM_I `0x68`, `0x70`, `0x71` or `0x73`;
any other value gives `-ENODEV`, so a Core with an MPU6886 or SH200Q is refused rather
than misread). Its permissions are `I2C`.

## Units and frame

| Value | Unit |
| --- | --- |
| `accel[3]` | m/s² (1 g is 9.80665) |
| `gyro[3]` | rad/s, with the calibrated bias already subtracted |
| `temp_c` | degrees Celsius |

The values are in the **board frame**. `imu.axes` in `board.yaml` says which chip axis
each board axis reads and with which sign, so an app written against the board's
X, Y and Z does not depend on how the chip is soldered. Without `imu.axes` the board
frame is the chip frame.

## API

```c
typedef struct { uint8_t accel_g; uint16_t gyro_dps; uint8_t dlpf_hz; } imu_config_t;
typedef struct { float accel[3]; float gyro[3]; float temp_c; } imu_sample_t;

const imu_config_t *imu_default_config(void);   /* +-4 g, 500 dps, 92 Hz */
int  imu_open(imu_t *d, const imu_config_t *cfg);
int  imu_init_fd(imu_t *d, int fd, uint8_t addr, const imu_config_t *cfg);
void imu_close(imu_t *d);
int  imu_read(imu_t *d, imu_sample_t *out);
int  imu_calibrate_gyro(imu_t *d, unsigned n, unsigned period_us, float max_p2p_rads);
int  imu_calibrate_gyro_stoppable(imu_t *d, unsigned n, unsigned period_us, float max_p2p_rads,
                                  int (*stop)(void *ctx), void *ctx);
void imu_axis_apply(const int idx[3], const int sign[3], const float chip[3], float out[3]);
```

- `imu_calibrate_gyro_stoppable` asks `stop(ctx)` before each sample; a non-zero answer ends
  it with `-ECANCELED` and the bias unchanged, so an app that must leave on request can.
- `imu_t` is yours: put it on the stack or in a struct you own. Nothing allocates.
- `imu_open` opens the board's I2C device at the board's address; `imu_init_fd` does the
  same on a descriptor you opened, which is what a test uses.
- `accel_g` is 2, 4, 8 or 16; `gyro_dps` is 250, 500, 1000 or 2000; `dlpf_hz` is 5, 10,
  20, 41, 92 or 184. Another value gives `-EINVAL`. A lower low-pass cuts noise and
  adds delay: for a control loop keep it above the loop's bandwidth.
- Every function returns 0 or `-errno`. After an error `imu_read` leaves its output
  untouched.
- `imu_calibrate_gyro` averages `n` samples taken `period_us` apart and keeps the mean as
  the gyro bias. It returns `-EAGAIN`, and keeps the old bias, when any axis moved by more
  than `max_p2p_rads` between its smallest and largest sample: calibrate only a sensor
  that is held still.
- `imu_axis_apply` is the pure axis permutation the library uses: board axis `i` is
  `sign[i] * chip[idx[i]]`.

## Example

```c
#include <duneos/imu.h>
#include <errno.h>
#include <math.h>

imu_t imu;
if (imu_open(&imu, imu_default_config()) != 0) return;

if (imu_calibrate_gyro(&imu, 200, 5000, 0.02f) == -EAGAIN) {
    /* it moved: ask the user to hold it still and try again */
}

imu_sample_t s;
if (imu_read(&imu, &s) == 0) {
    float tilt = atan2f(-s.accel[1], s.accel[2]);   /* radians, from gravity */
    use(tilt, s.gyro[0]);
}
imu_close(&imu);
```

## Adding a chip

Add `sdk/sensor/lib<type>.c` defining `const imu_backend_ops_t duneos_imu_ops` with an
`init` and a `read` that fill the chip's own frame in SI units and set `accel_scale` and
`gyro_scale`, then add the type to the board's allowed `imu.type` list. Axis mapping,
bias and the open/close plumbing come from `imu.c`.
