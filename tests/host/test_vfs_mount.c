/*
 * test_vfs_mount.c — the native VFS mount table, from the shipped source: the
 * longest-prefix rule with the root included, runtime unmount and remount, and
 * the mount-order listing.
 */
#include <errno.h>
#include <string.h>

#include "duneos/vfs_mount.h"
#include "tassert.h"

static const duneos_vfs_backend_t be_root = { .name = "root" };
static const duneos_vfs_backend_t be_data = { .name = "data" };
static const duneos_vfs_backend_t be_sd   = { .name = "sd" };
static const duneos_vfs_backend_t be_tmp  = { .name = "tmp" };
static const duneos_vfs_backend_t be_dev  = { .name = "dev" };

static void boot_mounts(duneos_vfs_mounts_t *t)
{
    duneos_vfs_mounts_init(t);
    CHECK_INT(duneos_vfs_mount(t, "/", &be_root, NULL), 0);
    CHECK_INT(duneos_vfs_mount(t, "/data", &be_data, NULL), 0);
    CHECK_INT(duneos_vfs_mount(t, "/sd", &be_sd, NULL), 0);
    CHECK_INT(duneos_vfs_mount(t, "/tmp", &be_tmp, NULL), 0);
    CHECK_INT(duneos_vfs_mount(t, "/dev", &be_dev, NULL), 0);
}

static void expect(const duneos_vfs_mounts_t *t, const char *path,
                   const char *mount, const char *rest)
{
    duneos_vfs_match_t m = { 0 };
    CHECK_INT(duneos_vfs_resolve(t, path, &m), 0);
    if (m.mount) {
        CHECK_STR(m.mount->path, mount);
        CHECK_STR(m.rest, rest);
    }
}

static void test_longest_prefix(void)
{
    duneos_vfs_mounts_t t;
    boot_mounts(&t);

    expect(&t, "/sd/a/b", "/sd", "/a/b");
    expect(&t, "/sdx", "/", "/sdx");
    expect(&t, "/", "/", "/");
    expect(&t, "/dev/input/event0", "/dev", "/input/event0");
    expect(&t, "/tmp", "/tmp", "/");
    expect(&t, "/tmp/", "/tmp", "/");
    expect(&t, "/bin/ls", "/", "/bin/ls");
    expect(&t, "/sd", "/sd", "/");
}

static void test_unmounted_prefix_falls_to_root(void)
{
    duneos_vfs_mounts_t t;
    duneos_vfs_mounts_init(&t);
    CHECK_INT(duneos_vfs_mount(&t, "/", &be_root, NULL), 0);
    CHECK_INT(duneos_vfs_mount(&t, "/sd", &be_sd, NULL), 0);

    expect(&t, "/data/x", "/", "/data/x");
}

static void test_nested_mount_wins(void)
{
    duneos_vfs_mounts_t t;
    boot_mounts(&t);
    CHECK_INT(duneos_vfs_mount(&t, "/dev/input", &be_dev, NULL), 0);

    expect(&t, "/dev/input/event0", "/dev/input", "/event0");
    expect(&t, "/dev/inputx", "/dev", "/inputx");
    expect(&t, "/dev/null", "/dev", "/null");
}

static void test_remount_keeps_the_others(void)
{
    duneos_vfs_mounts_t t;
    boot_mounts(&t);

    CHECK_INT(duneos_vfs_unmount(&t, "/sd"), 0);
    expect(&t, "/", "/", "/");
    expect(&t, "/tmp/x", "/tmp", "/x");
    expect(&t, "/dev/null", "/dev", "/null");
    expect(&t, "/sd/a", "/", "/sd/a");

    CHECK_INT(duneos_vfs_mount(&t, "/sd", &be_sd, NULL), 0);
    expect(&t, "/sd/a", "/sd", "/a");
    expect(&t, "/", "/", "/");
    expect(&t, "/tmp/x", "/tmp", "/x");
    expect(&t, "/dev/null", "/dev", "/null");
}

static void test_list_in_mount_order(void)
{
    duneos_vfs_mounts_t t;
    boot_mounts(&t);
    duneos_vfs_mount_t out[DUNEOS_VFS_MOUNT_MAX];

    CHECK_INT(duneos_vfs_list_mounts(&t, out, DUNEOS_VFS_MOUNT_MAX), 5);
    CHECK_STR(out[0].path, "/");
    CHECK_STR(out[1].path, "/data");
    CHECK_STR(out[2].path, "/sd");
    CHECK_STR(out[3].path, "/tmp");
    CHECK_STR(out[4].path, "/dev");

    CHECK_INT(duneos_vfs_unmount(&t, "/sd"), 0);
    CHECK_INT(duneos_vfs_mount(&t, "/sd", &be_sd, NULL), 0);
    CHECK_INT(duneos_vfs_list_mounts(&t, out, DUNEOS_VFS_MOUNT_MAX), 5);
    CHECK_STR(out[2].path, "/tmp");
    CHECK_STR(out[3].path, "/dev");
    CHECK_STR(out[4].path, "/sd");

    CHECK_INT(duneos_vfs_list_mounts(&t, out, 2), 5);
}

static void test_mount_refusals(void)
{
    duneos_vfs_mounts_t t;
    boot_mounts(&t);

    CHECK_INT(duneos_vfs_mount(&t, "/sd", &be_sd, NULL), -EEXIST);
    CHECK_INT(duneos_vfs_mount(&t, "sd", &be_sd, NULL), -EINVAL);
    CHECK_INT(duneos_vfs_mount(&t, "", &be_sd, NULL), -EINVAL);
    CHECK_INT(duneos_vfs_mount(&t, "/a/", &be_sd, NULL), -EINVAL);
    CHECK_INT(duneos_vfs_mount(&t, "/a//b", &be_sd, NULL), -EINVAL);
    CHECK_INT(duneos_vfs_mount(&t, "/a/./b", &be_sd, NULL), -EINVAL);
    CHECK_INT(duneos_vfs_mount(&t, "/a/..", &be_sd, NULL), -EINVAL);
    CHECK_INT(duneos_vfs_mount(&t, "/a", NULL, NULL), -EINVAL);
    CHECK_INT(duneos_vfs_mount(&t, "/a-very-long-mount-point", &be_sd, NULL), -EINVAL);
    CHECK_INT(duneos_vfs_unmount(&t, "/nope"), -ENOENT);
    CHECK_INT(duneos_vfs_unmount(&t, NULL), -ENOENT);

    char point[DUNEOS_VFS_MOUNT_PATH_MAX];
    for (int i = 5; i < DUNEOS_VFS_MOUNT_MAX; i++) {
        snprintf(point, sizeof(point), "/m%d", i);
        CHECK_INT(duneos_vfs_mount(&t, point, &be_sd, NULL), 0);
    }
    CHECK_INT(duneos_vfs_mount(&t, "/full", &be_sd, NULL), -ENOSPC);
}

static void test_resolve_refusals(void)
{
    duneos_vfs_mounts_t t;
    duneos_vfs_match_t m;
    duneos_vfs_mounts_init(&t);

    CHECK_INT(duneos_vfs_resolve(&t, "/x", &m), -ENOENT);
    CHECK_INT(duneos_vfs_mount(&t, "/sd", &be_sd, NULL), 0);
    CHECK_INT(duneos_vfs_resolve(&t, "/x", &m), -ENOENT);
    CHECK_INT(duneos_vfs_resolve(&t, "x", &m), -EINVAL);
    CHECK_INT(duneos_vfs_resolve(&t, NULL, &m), -EINVAL);
}

static void test_context_travels_with_the_mount(void)
{
    duneos_vfs_mounts_t t;
    int a = 1, b = 2;
    duneos_vfs_mounts_init(&t);
    CHECK_INT(duneos_vfs_mount(&t, "/", &be_root, &a), 0);
    CHECK_INT(duneos_vfs_mount(&t, "/sd", &be_sd, &b), 0);

    duneos_vfs_match_t m;
    CHECK_INT(duneos_vfs_resolve(&t, "/sd/f", &m), 0);
    CHECK(m.mount->ctx == &b);
    CHECK(m.mount->backend == &be_sd);
}

int main(void)
{
    test_longest_prefix();
    test_unmounted_prefix_falls_to_root();
    test_nested_mount_wins();
    test_remount_keeps_the_others();
    test_list_in_mount_order();
    test_mount_refusals();
    test_resolve_refusals();
    test_context_travels_with_the_mount();
    return t_report("test_vfs_mount");
}
