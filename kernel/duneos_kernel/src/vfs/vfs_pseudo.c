#include "vfs_procfs.h"
#include "vfs_sysfs.h"

#include "board_config.h"
#include "duneos/klog.h"
#include "duneos/vfs_posix.h"

static const char *TAG = "duneos/pseudofs";

int duneos_vfs_mount_pseudofs(void)
{
#ifdef DUNEOS_HAVE_BATTERY
    /* A kernel driver registered its ops at init and wins; with none, the gauge is a
     * userspace library and the attributes wait for its daemon. */
    duneos_sysfs_power_supply_userspace();
#endif
    int rc = duneos_vfs_mount_native("/sys", &duneos_sysfs_backend, duneos_sysfs_fs());
    if (rc < 0) klog_w(TAG, "mount /sys: %d", rc);
    int rc2 = duneos_vfs_mount_native("/proc", &duneos_procfs_backend, duneos_procfs_fs());
    if (rc2 < 0) klog_w(TAG, "mount /proc: %d", rc2);
    return rc < 0 ? rc : rc2;
}
