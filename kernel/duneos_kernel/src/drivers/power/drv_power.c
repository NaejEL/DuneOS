/*
 * /dev/power — wake locks and deep sleep (ADR 067).
 *
 * The lock belongs to the descriptor: its handle sits in the fd's private bytes,
 * and close() gives the locks back. The supervisor closes what a dying app left
 * open, so an app that crashes holding the display does not keep it lit.
 */
#include "duneos/dev_driver.h"
#include "duneos/driver_init.h"
#include "duneos/pm.h"
#include "duneos/pm_ioctl.h"
#include "duneos/pm_lock.h"
#include "duneos/supervisor.h"

#include <errno.h>
#include <string.h>

_Static_assert(sizeof(int) <= DUNEOS_DEV_PRIV_SIZE, "the lock handle must fit in the fd");

static int fail(int neg_errno)
{
    errno = -neg_errno;
    return -1;
}

static int *handle_of(duneos_devfd_t *fd)
{
    return (int *)(void *)fd->priv;
}

static int power_init(void)
{
    duneos_pm_init();
    return 0;
}

static int power_open(duneos_devfd_t *fd, int flags)
{
    (void)flags;
    int h = duneos_pm_open("app");
    if (h < 0)
        return fail(h);
    *handle_of(fd) = h;
    return 0;
}

static int power_close(duneos_devfd_t *fd)
{
    duneos_pm_close(*handle_of(fd));
    return 0;
}

static int lock_op(duneos_devfd_t *fd, void *arg, bool acquire)
{
    if (!duneos_supervisor_check_user_ptr(arg, sizeof(uint32_t)))
        return fail(-EFAULT);
    uint32_t mask;
    memcpy(&mask, arg, sizeof mask);
    int rc = acquire ? duneos_pm_acquire(*handle_of(fd), mask)
                     : duneos_pm_release(*handle_of(fd), mask);
    return rc < 0 ? fail(rc) : 0;
}

static int power_ioctl(duneos_devfd_t *fd, int cmd, void *arg)
{
    switch (cmd) {
    case PM_LOCK_ACQUIRE:
        return lock_op(fd, arg, true);
    case PM_LOCK_RELEASE:
        return lock_op(fd, arg, false);
    case PM_GET_STATUS:
        if (!duneos_supervisor_check_user_ptr(arg, sizeof(pm_status_t)))
            return fail(-EFAULT);
        duneos_pm_status((pm_status_t *)arg);
        return 0;
    case PM_SUSPEND: {
        if (!duneos_supervisor_check_user_ptr(arg, sizeof(pm_suspend_t)))
            return fail(-EFAULT);
        pm_suspend_t req;
        memcpy(&req, arg, sizeof req);
        int rc = duneos_pm_suspend(req.flags, req.timer_s);
        return rc < 0 ? fail(rc) : 0;
    }
    default:
        return fail(-ENOTTY);
    }
}

static const duneos_dev_driver_t s_drv_power = {
    .name  = "power",
    .init  = power_init,
    .open  = power_open,
    .close = power_close,
    .ioctl = power_ioctl,
};

void drv_power_register(void)
{
    duneos_dev_register(&s_drv_power);
}

DUNEOS_DRIVER_REGISTER(5, drv_power_register);
