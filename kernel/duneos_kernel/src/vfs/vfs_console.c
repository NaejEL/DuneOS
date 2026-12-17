#include "duneos/vfs_console.h"

static const char *const s_console_points[] = {
    "/dev/console", "/dev/uart", "/dev/usbserjtag", "/dev/secondary", "/dev/cdcacm",
};

int duneos_vfs_mount_console(duneos_vfs_mounts_t *t, const duneos_vfs_backend_t *backend)
{
    if (!backend) return 0;
    for (size_t i = 0; i < sizeof(s_console_points) / sizeof(s_console_points[0]); i++) {
        int rc = duneos_vfs_mount(t, s_console_points[i], backend, NULL);
        if (rc != 0) return rc;
    }
    return 0;
}
