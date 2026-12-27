#include "duneos/dev_driver.h"
#include "duneos/driver_init.h"
#include "duneos/i2c_ioctl.h"
#include "i2c_bus.h"
#include "pinmux.h"
#ifdef CONFIG_DUNEOS_DRV_AXP202
#include "power/drv_axp202.h"
#endif
#include "board_config.h"

#include <errno.h>
#include <stdint.h>

/* Per-fd state: address set with I2C_SLAVE, used by read()/write(). */
typedef struct {
    uint16_t addr;
} i2c_priv_t;

_Static_assert(sizeof(i2c_priv_t) <= DUNEOS_DEV_PRIV_SIZE, "i2c_priv_t too large");

#ifdef DUNEOS_I2C0_SHARED_ID
static const int8_t k_i2c_pins[] = { DUNEOS_I2C0_SDA_PIN, DUNEOS_I2C0_SCL_PIN };
static const pinmux_fn_t s_i2c_pm = {
    .node       = "i2c-0",
    .group      = DUNEOS_I2C0_SHARED_ID,
    .observable = true,
    .npins      = sizeof(k_i2c_pins),
    .pins       = k_i2c_pins,
    .hw_init    = i2c_bus_init,
    .hw_deinit  = i2c_bus_deinit,
};

static int i2c_open_cb(duneos_devfd_t *fd, int flags)
{
    (void)fd; (void)flags;
    return pinmux_open(&s_i2c_pm);
}

static int i2c_close_cb(duneos_devfd_t *fd)
{
    (void)fd;
    pinmux_close(&s_i2c_pm);
    return 0;
}

static int i2c_run(const struct i2c_msg *msgs, int num)
{
    if (!pinmux_enter(&s_i2c_pm)) { errno = ENODEV; return -1; }
    int n = i2c_transfer(msgs, num);
    pinmux_leave(&s_i2c_pm);
    return n;
}

static int i2c_reset(void)
{
    int rc = pinmux_reinit(&s_i2c_pm);
    if (rc < 0) { errno = -rc; return -1; }
    return 0;
}
#else
static int i2c_run(const struct i2c_msg *msgs, int num) { return i2c_transfer(msgs, num); }
static int i2c_reset(void) { return i2c_bus_reinit(); }
#endif

/* The power chip's registers are read here (battery_daemon) and written by its driver only: a
 * wrong one cuts the supply of the CPU. A one-byte write is the register pointer of a read. */
static bool kernel_owned_write(const struct i2c_msg *msgs, int num)
{
#ifdef CONFIG_DUNEOS_DRV_AXP202
    for (int i = 0; i < num; i++)
        if (!(msgs[i].flags & I2C_M_RD) && msgs[i].len > 1 && drv_axp202_owns(msgs[i].addr))
            return true;
#else
    (void)msgs; (void)num;
#endif
    return false;
}

static int i2c_ioctl_cb(duneos_devfd_t *fd, int cmd, void *arg)
{
    i2c_priv_t *p = (i2c_priv_t *)fd->priv;
    switch (cmd) {
    case I2C_SLAVE:
        p->addr = (uint16_t)(uintptr_t)arg;     /* address passed by value, Linux-style */
        return 0;
    case I2C_RDWR: {
        struct i2c_rdwr_ioctl_data *d = arg;
        if (!d || !d->msgs || d->nmsgs == 0) { errno = EINVAL; return -1; }
        if (kernel_owned_write(d->msgs, (int)d->nmsgs)) { errno = EBUSY; return -1; }
        int n = i2c_run(d->msgs, (int)d->nmsgs);
        if (n < (int)d->nmsgs) { errno = EIO; return -1; }
        return 0;
    }
    case I2C_RESET:
        return i2c_reset();
    default:
        errno = ENOTTY;
        return -1;
    }
}

static ssize_t i2c_write_cb(duneos_devfd_t *fd, const void *buf, size_t len)
{
    if (len == 0) return 0;                      /* POSIX no-op; probe via I2C_RDWR */
    i2c_priv_t *p = (i2c_priv_t *)fd->priv;
    struct i2c_msg m = {
        .addr  = p->addr,
        .flags = 0,
        .len   = (uint16_t)len,
        .buf   = (uint8_t *)(uintptr_t)buf,
    };
    if (kernel_owned_write(&m, 1)) { errno = EBUSY; return -1; }
    if (i2c_run(&m, 1) != 1) { errno = EIO; return -1; }
    return (ssize_t)len;
}

static ssize_t i2c_read_cb(duneos_devfd_t *fd, void *buf, size_t len)
{
    if (len == 0) return 0;
    i2c_priv_t *p = (i2c_priv_t *)fd->priv;
    struct i2c_msg m = {
        .addr  = p->addr,
        .flags = I2C_M_RD,
        .len   = (uint16_t)len,
        .buf   = (uint8_t *)buf,
    };
    if (i2c_run(&m, 1) != 1) { errno = EIO; return -1; }
    return (ssize_t)len;
}

static const duneos_dev_driver_t s_drv_i2c = {
    .name  = "i2c-0",
#ifdef DUNEOS_I2C0_SHARED_ID
    .open  = i2c_open_cb,
    .close = i2c_close_cb,
#endif
    .read  = i2c_read_cb,
    .write = i2c_write_cb,
    .ioctl = i2c_ioctl_cb,
};

void drv_i2c_register(void)
{
#ifndef DUNEOS_I2C0_SHARED_ID
    i2c_bus_init();
#endif
    duneos_dev_register(&s_drv_i2c);
}

DUNEOS_DRIVER_REGISTER(1, drv_i2c_register);
