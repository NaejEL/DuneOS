/*
 * test_vfs_console.c — the console names the core VFS hands to the SDK's passthrough
 * (kernel/duneos_kernel/src/vfs/vfs_console.c), over the real mount table and a fake
 * devfs at /dev.
 */
#include <errno.h>
#include <string.h>

#include "duneos/vfs_console.h"
#include "tassert.h"

static const duneos_vfs_backend_t be_root    = { .name = "root" };
static const duneos_vfs_backend_t be_dev     = { .name = "dev" };
static const duneos_vfs_backend_t be_console = { .name = "console", .whole_path = true };

static const char *const k_names[] = {
    "/dev/console", "/dev/uart", "/dev/usbserjtag", "/dev/secondary",
};

static void boot_mounts(duneos_vfs_mounts_t *t)
{
    duneos_vfs_mounts_init(t);
    CHECK_INT(duneos_vfs_mount(t, "/", &be_root, NULL), 0);
    CHECK_INT(duneos_vfs_mount(t, "/dev", &be_dev, NULL), 0);
}

static const duneos_vfs_backend_t *owner(const duneos_vfs_mounts_t *t, const char *path)
{
    duneos_vfs_match_t m = { 0 };
    if (duneos_vfs_resolve(t, path, &m) != 0 || !m.mount) return NULL;
    return m.mount->backend;
}

static void test_the_platform_backend_owns_the_console_names(void)
{
    duneos_vfs_mounts_t t;
    boot_mounts(&t);
    CHECK_INT(duneos_vfs_mount_console(&t, &be_console), 0);

    for (size_t i = 0; i < sizeof(k_names) / sizeof(k_names[0]); i++)
        CHECK(owner(&t, k_names[i]) == &be_console);
    CHECK(owner(&t, "/dev/uart/0") == &be_console);
    CHECK(owner(&t, "/dev/null") == &be_dev);
    CHECK(owner(&t, "/dev/consolex") == &be_dev);
    CHECK(owner(&t, "/dev/cdcacm") == &be_dev);       /* ESP-IDF's console over TinyUSB: not built */
}

static void test_no_backend_leaves_the_names_to_devfs(void)
{
    duneos_vfs_mounts_t t;
    boot_mounts(&t);
    int before = t.count;
    CHECK_INT(duneos_vfs_mount_console(&t, NULL), 0);
    CHECK_INT(t.count, before);

    for (size_t i = 0; i < sizeof(k_names) / sizeof(k_names[0]); i++)
        CHECK(owner(&t, k_names[i]) == &be_dev);
}

static void test_a_second_mount_reports_the_error(void)
{
    duneos_vfs_mounts_t t;
    boot_mounts(&t);
    CHECK_INT(duneos_vfs_mount_console(&t, &be_console), 0);
    CHECK_INT(duneos_vfs_mount_console(&t, &be_console), -EEXIST);
}

int main(void)
{
    test_the_platform_backend_owns_the_console_names();
    test_no_backend_leaves_the_names_to_devfs();
    test_a_second_mount_reports_the_error();
    return t_report("test_vfs_console");
}
