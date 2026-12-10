/*
 * kernel/duneos_kernel/src/fs_perm.c — the FS_WRITE decision (PERM-01),
 * compiled from the shipped source. The O_* values are the host's on both
 * sides of the call, so the flag cases hold for the target's values too.
 */

#include <errno.h>
#include <fcntl.h>

#include "duneos/abi.h"
#include "duneos/fs_perm.h"
#include "tassert.h"

#define W DUNEOS_PERM_FS_WRITE
#define ALL_BUT_W (~DUNEOS_PERM_FS_WRITE)

static void check_case(uint32_t perms, duneos_fs_op_t op, const char *path,
                       int flags, int want, const char *what)
{
    int got = duneos_fs_perm_check(perms, op, path, flags);
    if (got != want) fprintf(stderr, "  case: %s\n", what);
    CHECK_INT(got, want);
}

static void test_path_ops(void)
{
    static const duneos_fs_op_t ops[] = {
        DUNEOS_FS_OP_UNLINK, DUNEOS_FS_OP_RENAME,
        DUNEOS_FS_OP_MKDIR,  DUNEOS_FS_OP_RMDIR,
    };
    for (size_t i = 0; i < sizeof(ops) / sizeof(ops[0]); i++) {
        const char *n = duneos_fs_op_name(ops[i]);
        check_case(W, ops[i], "/data/a", 0, 0, n);
        check_case(W | DUNEOS_PERM_FS_READ, ops[i], "/sd/a", 0, 0, n);
        check_case(0, ops[i], "/data/a", 0, -EACCES, n);
        check_case(ALL_BUT_W, ops[i], "/tmp/a", 0, -EACCES, n);
        /* The /dev/ exemption is for open only. */
        check_case(0, ops[i], "/dev/gpiochip0", 0, -EACCES, n);
        check_case(0, ops[i], NULL, 0, -EACCES, n);
    }
    CHECK_STR(duneos_fs_op_name(DUNEOS_FS_OP_OPEN), "open");
    CHECK_STR(duneos_fs_op_name(DUNEOS_FS_OP_UNLINK), "unlink");
    CHECK_STR(duneos_fs_op_name(DUNEOS_FS_OP_RENAME), "rename");
    CHECK_STR(duneos_fs_op_name(DUNEOS_FS_OP_MKDIR), "mkdir");
    CHECK_STR(duneos_fs_op_name(DUNEOS_FS_OP_RMDIR), "rmdir");
}

static void test_open_flags(void)
{
    static const struct { int flags; const char *what; } writes[] = {
        { O_WRONLY,                     "O_WRONLY" },
        { O_RDWR,                       "O_RDWR" },
        { O_RDONLY | O_CREAT,           "O_CREAT" },
        { O_RDONLY | O_TRUNC,           "O_TRUNC" },
        { O_RDONLY | O_APPEND,          "O_APPEND" },
        { O_WRONLY | O_CREAT | O_TRUNC, "O_WRONLY|O_CREAT|O_TRUNC" },
        { O_RDWR | O_APPEND,            "O_RDWR|O_APPEND" },
    };
    for (size_t i = 0; i < sizeof(writes) / sizeof(writes[0]); i++) {
        check_case(0, DUNEOS_FS_OP_OPEN, "/data/a", writes[i].flags, -EACCES,
                   writes[i].what);
        check_case(ALL_BUT_W, DUNEOS_FS_OP_OPEN, "/sd/a", writes[i].flags,
                   -EACCES, writes[i].what);
        check_case(W, DUNEOS_FS_OP_OPEN, "/data/a", writes[i].flags, 0,
                   writes[i].what);
    }

    check_case(0, DUNEOS_FS_OP_OPEN, "/data/a", O_RDONLY, 0, "O_RDONLY, perms 0");
    check_case(W, DUNEOS_FS_OP_OPEN, "/data/a", O_RDONLY, 0, "O_RDONLY, FS_WRITE");
    check_case(0, DUNEOS_FS_OP_OPEN, "/tmp/x", O_RDONLY | O_NONBLOCK, 0,
               "O_RDONLY|O_NONBLOCK");
    check_case(0, DUNEOS_FS_OP_OPEN, NULL, O_RDONLY, 0, "O_RDONLY, NULL path");
    check_case(0, DUNEOS_FS_OP_OPEN, "/tmp/x", O_WRONLY | O_CREAT, -EACCES,
               "/tmp/x O_WRONLY|O_CREAT");
}

static void test_dev_exemption(void)
{
    static const char *exempt[] = {
        "/dev/gpiochip0", "/dev/i2c-0", "/dev/ttyUSB0", "/dev/fb0",
        "/dev/input/event0", "/dev/./uart0", "/dev/..x", "/dev/x..",
    };
    for (size_t i = 0; i < sizeof(exempt) / sizeof(exempt[0]); i++) {
        check_case(0, DUNEOS_FS_OP_OPEN, exempt[i], O_RDWR, 0, exempt[i]);
        check_case(0, DUNEOS_FS_OP_OPEN, exempt[i], O_WRONLY | O_CREAT, 0,
                   exempt[i]);
    }

    static const char *not_exempt[] = {
        "/devx/a", "/dev", "/dev/../data/a", "/dev/..", "/dev/a/../../data/a",
        "/dev//..", "dev/gpiochip0", "./dev/gpiochip0", "//dev/gpiochip0",
        "/DEV/gpiochip0", "/data/dev/x", "",
    };
    for (size_t i = 0; i < sizeof(not_exempt) / sizeof(not_exempt[0]); i++)
        check_case(0, DUNEOS_FS_OP_OPEN, not_exempt[i], O_WRONLY, -EACCES,
                   not_exempt[i]);
    check_case(0, DUNEOS_FS_OP_OPEN, NULL, O_WRONLY, -EACCES, "NULL path");
}

int main(void)
{
    test_path_ops();
    test_open_flags();
    test_dev_exemption();
    return t_report("test_fs_perm");
}
