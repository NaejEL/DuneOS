#include "bala_hw.h"

#include <errno.h>
#include <fcntl.h>
#include <time.h>
#include <unistd.h>

#include "duneos/m5bala.h"

extern int usleep(unsigned int useconds);

int bala_hw_open_bus(bala_hw_t *hw)
{
    hw->imu_open = false;
    hw->base_fd = open(BALA_BASE_DEV, O_RDWR);
    return hw->base_fd < 0 ? -ENODEV : 0;
}

int bala_hw_open(bala_hw_t *hw)
{
    int rc = bala_hw_open_bus(hw);
    if (rc != 0) return rc;
    (void)m5bala_stop(hw->base_fd);
    rc = imu_open(&hw->imu, NULL);
    if (rc != 0) return rc;
    hw->imu_open = true;
    if (m5bala_probe(hw->base_fd) != 0) return -ENXIO;
    return 0;
}

void bala_hw_close(bala_hw_t *hw)
{
    if (hw->imu_open) imu_close(&hw->imu);
    hw->imu_open = false;
    if (hw->base_fd >= 0) close(hw->base_fd);
    hw->base_fd = -1;
}

static int op_imu_who(void *ctx, uint8_t *who)
{
    bala_hw_t *hw = ctx;
    *who = hw->imu.who;
    return hw->imu_open ? 0 : -ENODEV;
}

static int op_imu_read(void *ctx, float accel[3], float gyro[3])
{
    bala_hw_t *hw = ctx;
    imu_sample_t s;
    int rc = imu_read(&hw->imu, &s);
    if (rc != 0) return rc;
    for (int i = 0; i < 3; i++) { accel[i] = s.accel[i]; gyro[i] = s.gyro[i]; }
    return 0;
}

static int op_base_read(void *ctx, int *e0, int *e1)
{
    return m5bala_read_counts(((bala_hw_t *)ctx)->base_fd, e0, e1);
}

static int op_motors(void *ctx, int m0, int m1)
{
    return m5bala_set_motors(((bala_hw_t *)ctx)->base_fd, m0, m1);
}

static uint32_t op_now_us(void *ctx)
{
    (void)ctx;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u);
}

static void op_sleep_ms(void *ctx, unsigned ms)
{
    (void)ctx;
    usleep(ms * 1000u);
}

bala_hw_ops_t bala_hw_ops(bala_hw_t *hw)
{
    bala_hw_ops_t o = { hw, op_imu_who, op_imu_read, op_base_read, op_motors, op_now_us, op_sleep_ms };
    return o;
}
