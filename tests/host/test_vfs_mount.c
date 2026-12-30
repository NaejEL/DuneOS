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

    CHECK_INT(duneos_vfs_mounts_list(&t, out, DUNEOS_VFS_MOUNT_MAX), 5);
    CHECK_STR(out[0].path, "/");
    CHECK_STR(out[1].path, "/data");
    CHECK_STR(out[2].path, "/sd");
    CHECK_STR(out[3].path, "/tmp");
    CHECK_STR(out[4].path, "/dev");

    CHECK_INT(duneos_vfs_unmount(&t, "/sd"), 0);
    CHECK_INT(duneos_vfs_mount(&t, "/sd", &be_sd, NULL), 0);
    CHECK_INT(duneos_vfs_mounts_list(&t, out, DUNEOS_VFS_MOUNT_MAX), 5);
    CHECK_STR(out[2].path, "/tmp");
    CHECK_STR(out[3].path, "/dev");
    CHECK_STR(out[4].path, "/sd");

    CHECK_INT(duneos_vfs_mounts_list(&t, out, 2), 5);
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

static void test_a_whole_path_backend_gets_the_full_path(void)
{
    static const duneos_vfs_backend_t be_console = { .name = "console", .whole_path = true };
    duneos_vfs_mounts_t t;
    boot_mounts(&t);
    CHECK_INT(duneos_vfs_mount(&t, "/dev/uart", &be_console, NULL), 0);
    CHECK_INT(duneos_vfs_mount(&t, "/dev/usbserjtag", &be_console, NULL), 0);

    expect(&t, "/dev/uart/0", "/dev/uart", "/dev/uart/0");
    expect(&t, "/dev/usbserjtag", "/dev/usbserjtag", "/dev/usbserjtag");
    expect(&t, "/dev/uart0", "/dev", "/uart0");           /* not a component boundary */
    expect(&t, "/dev/input/event0", "/dev", "/input/event0");
    expect(&t, "/tmp/x", "/tmp", "/x");
}

static void test_the_table_holds_the_boot_mounts_and_the_console_points(void)
{
    duneos_vfs_mounts_t t;
    boot_mounts(&t);
    static const char *const console[] = { "/dev/console", "/dev/uart", "/dev/usbserjtag",
                                           "/dev/secondary", "/dev/cdcacm" };
    for (unsigned i = 0; i < sizeof(console) / sizeof(console[0]); i++)
        CHECK_INT(duneos_vfs_mount(&t, console[i], &be_dev, NULL), 0);
    CHECK_INT(t.count, 10);
    CHECK(DUNEOS_VFS_MOUNT_MAX >= 10);
}

/* What mount and df list, by index; NULL-terminated. */
static void expect_listed(const duneos_vfs_mounts_t *t, const char *const *want)
{
    unsigned i = 0;
    for (; want[i]; i++) {
        const duneos_vfs_mount_t *m = duneos_vfs_mounts_nth(t, i);
        CHECK(m != NULL);
        if (m) CHECK_STR(m->path, want[i]);
    }
    CHECK(duneos_vfs_mounts_nth(t, i) == NULL);
}

static bool card_in(void *ctx) { return *(const bool *)ctx; }

static void test_the_card_is_listed_while_its_file_system_is_mounted(void)
{
    static const duneos_vfs_backend_t be_card    = { .name = "fatfs", .mounted = card_in };
    static const duneos_vfs_backend_t be_console = { .name = "console", .whole_path = true };
    static const char *const without[] = { "/", "/tmp", "/data", NULL };
    static const char *const with[]    = { "/", "/sd", "/tmp", "/data", NULL };
    bool                in = true;
    duneos_vfs_mounts_t t;

    duneos_vfs_mounts_init(&t);
    CHECK_INT(duneos_vfs_mount(&t, "/", &be_root, NULL), 0);
    CHECK_INT(duneos_vfs_mount(&t, "/dev/console", &be_console, NULL), 0);
    CHECK_INT(duneos_vfs_mount(&t, "/tmp", &be_dev, NULL), 0);
    CHECK_INT(duneos_vfs_mount(&t, "/data", &be_root, NULL), 0);
    expect_listed(&t, without);             /* no card since the boot: never in the table */

    duneos_vfs_mounts_init(&t);
    CHECK_INT(duneos_vfs_mount(&t, "/", &be_root, NULL), 0);
    CHECK_INT(duneos_vfs_mount(&t, "/sd", &be_card, &in), 0);
    CHECK_INT(duneos_vfs_mount(&t, "/tmp", &be_dev, NULL), 0);
    CHECK_INT(duneos_vfs_mount(&t, "/data", &be_root, NULL), 0);
    expect_listed(&t, with);                /* also while a PC holds it: it is not unmounted */
    in = false;                             /* umount /sd: it keeps its place in the table */
    expect_listed(&t, without);
    CHECK_INT(t.count, 4);
    duneos_vfs_match_t m;
    CHECK_INT(duneos_vfs_resolve(&t, "/sd/x", &m), 0);
    CHECK_STR(m.mount->path, "/sd");        /* so a path on it never falls to the flash */
    in = true;                              /* mount /sd */
    expect_listed(&t, with);
}

int main(void)
{
    test_the_card_is_listed_while_its_file_system_is_mounted();
    test_a_whole_path_backend_gets_the_full_path();
    test_the_table_holds_the_boot_mounts_and_the_console_points();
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
