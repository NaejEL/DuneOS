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
#include <string.h>

/* The node is readable by anyone with FS_READ (fs_perm.c); a change to the card
 * needs FS_WRITE as well, asked here because the open-time check only sees the
 * node (ADR 047, ADR 055). */
static int run_admin(sd_admin_op_t op, int (*act)(const char *), const char *arg)
{
    sd_admin_state_t st = {
        .permitted      = duneos_supervisor_fs_permit(DUNEOS_FS_OP_MKDIR, "/sd", 0) == 0,
        .mounted        = duneos_vfs_sd_mounted(),
        .msc_registered = duneos_vfs_sd_msc_registered(),
        .msc_host_owns  = duneos_vfs_sd_host_owns(),
    };
#if DUNEOS_SD_SDMMC
    if (op == SD_ADMIN_REMOUNT && st.mounted && duneos_vfs_sd_card_gone())
        st.mounted = false;
#endif
    int rc = sd_admin_begin(op, &st);
    if (rc == 0) {
        rc = act(arg);
        sd_admin_end();
    }
    if (rc < 0) {
        errno = -rc;
        return -1;
    }
    return 0;
}

static int act_eject(const char *arg)   { (void)arg; return duneos_vfs_sd_eject(); }
static int act_remount(const char *arg) { (void)arg; return duneos_vfs_sd_remount(); }
static int act_format(const char *arg)  { return duneos_vfs_sd_format(arg); }

/* FORMAT's arg is 0, or a NUL-terminated label in a buffer of SDCTL_LABEL_MAX bytes. */
static int sdctl_format(void *arg)
{
    char label[SDCTL_LABEL_MAX];
    if (!arg)
        return run_admin(SD_ADMIN_FORMAT, act_format, NULL);
    if (!duneos_supervisor_check_user_ptr(arg, SDCTL_LABEL_MAX)) {
        errno = EFAULT;
        return -1;
    }
    memcpy(label, arg, SDCTL_LABEL_MAX);
    if (!memchr(label, '\0', SDCTL_LABEL_MAX)) {
        errno = EINVAL;
        return -1;
    }
    char norm[SDCTL_LABEL_MAX];
    int rc = sd_admin_label_normalize(label, norm);
    if (rc != 0) {
        errno = -rc;
        return -1;
    }
    return run_admin(SD_ADMIN_FORMAT, act_format, norm);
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
    case SDCTL_EJECT:   return run_admin(SD_ADMIN_EJECT, act_eject, NULL);
    case SDCTL_REMOUNT: return run_admin(SD_ADMIN_REMOUNT, act_remount, NULL);
    case SDCTL_FORMAT:  return sdctl_format(arg);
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
