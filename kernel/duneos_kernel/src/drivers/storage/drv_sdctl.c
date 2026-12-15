#include "board_config.h"
#include "duneos/vfs.h"

#if DUNEOS_HAS_SD

#include "duneos/dev_driver.h"
#include "duneos/driver_init.h"
#include "duneos/fs_perm.h"
#include "duneos/sd_admin.h"
#include "duneos/sd_ioctl.h"
#include "duneos/supervisor.h"

#include <errno.h>

/* The node is readable by anyone with FS_READ (fs_perm.c); a change to the card
 * needs FS_WRITE as well, asked here because the open-time check only sees the
 * node (ADR 047, ADR 055). */
static int run_admin(sd_admin_op_t op, int (*act)(void))
{
    sd_admin_state_t st = {
        .permitted      = duneos_supervisor_fs_permit(DUNEOS_FS_OP_MKDIR, "/sd", 0) == 0,
        .mounted        = duneos_vfs_sd_mounted(),
        .msc_registered = duneos_vfs_sd_msc_registered(),
        .msc_host_owns  = duneos_vfs_sd_host_owns(),
    };
    int rc = sd_admin_begin(op, &st);
    if (rc == 0) {
        rc = act();
        sd_admin_end();
    }
    if (rc < 0) {
        errno = -rc;
        return -1;
    }
    return 0;
}

static int sdctl_ioctl(duneos_devfd_t *fd, int cmd, void *arg)
{
    (void)fd;
    switch (cmd) {
    case SDCTL_GET_INFO:
        if (!duneos_supervisor_check_user_ptr(arg, sizeof(sdctl_info_t))) {
            errno = EFAULT;
            return -1;
        }
        duneos_vfs_sd_info((struct sdctl_info *)arg);
        return 0;
    case SDCTL_EJECT:   return run_admin(SD_ADMIN_EJECT, duneos_vfs_sd_eject);
    case SDCTL_REMOUNT: return run_admin(SD_ADMIN_REMOUNT, duneos_vfs_sd_remount);
    case SDCTL_FORMAT:  return run_admin(SD_ADMIN_FORMAT, duneos_vfs_sd_format);
    default:
        errno = ENOTTY;
        return -1;
    }
}

static const duneos_dev_driver_t s_drv_sdctl = {
    .name  = "sdctl",
    .ioctl = sdctl_ioctl,
};

void drv_sdctl_register(void)
{
    duneos_dev_register(&s_drv_sdctl);
}

DUNEOS_DRIVER_REGISTER(5, drv_sdctl_register);

#endif /* DUNEOS_HAS_SD */
