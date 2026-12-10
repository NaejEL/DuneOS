/*
 * libdune/src/libdune_data.c — duneos_data_path(), compiled from the shipped
 * source. mkdir() and duneos_fs_info() are the two calls it makes into the
 * system; both are stubbed here so each case controls what /data looks like.
 */

#define _XOPEN_SOURCE 700  /* S_IFDIR / S_IFREG for the stat() stub */

#include <errno.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>

#include "duneos/libdune.h"
#include "tassert.h"

int duneos_fs_info(const char *path, uint64_t *total, uint64_t *freeb);

static int  s_fs_info_rc;
static int  s_mkdir_errno;
static int  s_mkdir_calls;
static int  s_fs_info_calls;
static int  s_stat_calls;
static mode_t s_stat_mode;
static char s_mkdir_path[128];
static char s_fs_info_path[128];

int duneos_fs_info(const char *path, uint64_t *total, uint64_t *freeb)
{
    s_fs_info_calls++;
    snprintf(s_fs_info_path, sizeof(s_fs_info_path), "%s", path);
    if (s_fs_info_rc) return s_fs_info_rc;
    *total = 65536;
    *freeb = 32768;
    return 0;
}

int mkdir(const char *path, mode_t mode)
{
    (void)mode;
    s_mkdir_calls++;
    snprintf(s_mkdir_path, sizeof(s_mkdir_path), "%s", path);
    if (s_mkdir_errno) {
        errno = s_mkdir_errno;
        return -1;
    }
    return 0;
}

int stat(const char *path, struct stat *st)
{
    (void)path;
    s_stat_calls++;
    memset(st, 0, sizeof(*st));
    st->st_mode = s_stat_mode;
    return 0;
}

static void reset(void)
{
    s_fs_info_rc = 0;
    s_mkdir_errno = 0;
    s_mkdir_calls = 0;
    s_fs_info_calls = 0;
    s_stat_calls = 0;
    s_stat_mode = S_IFDIR | 0755;
    s_mkdir_path[0] = '\0';
    s_fs_info_path[0] = '\0';
}

static void test_builds_paths(void)
{
    char out[64];

    reset();
    memset(out, 'x', sizeof(out));
    CHECK_INT(duneos_data_path("notes", "state.bin", out, sizeof(out)), 0);
    CHECK_STR(out, "/data/notes/state.bin");

    reset();
    memset(out, 'x', sizeof(out));
    CHECK_INT(duneos_data_path("notes", NULL, out, sizeof(out)), 0);
    CHECK_STR(out, "/data/notes");
}

static void test_truncation(void)
{
    const char *full = "/data/notes/state.bin";
    size_t exact = strlen(full) + 1;
    char out[64];

    reset();
    memset(out, 'x', sizeof(out));
    CHECK_INT(duneos_data_path("notes", "state.bin", out, exact - 1), -ENAMETOOLONG);
    CHECK(memchr(out, '\0', exact - 1) != NULL);
    CHECK_STR(out, "");
    CHECK_INT(s_mkdir_calls, 0);

    reset();
    memset(out, 'x', sizeof(out));
    CHECK_INT(duneos_data_path("notes", "state.bin", out, exact), 0);
    CHECK_STR(out, full);

    const char *dir = "/data/notes";
    size_t dir_exact = strlen(dir) + 1;

    reset();
    memset(out, 'x', sizeof(out));
    CHECK_INT(duneos_data_path("notes", NULL, out, dir_exact - 1), -ENAMETOOLONG);
    CHECK_STR(out, "");

    reset();
    memset(out, 'x', sizeof(out));
    CHECK_INT(duneos_data_path("notes", NULL, out, dir_exact), 0);
    CHECK_STR(out, dir);

    reset();
    memset(out, 'x', sizeof(out));
    CHECK_INT(duneos_data_path("notes", NULL, out, 1), -ENAMETOOLONG);
    CHECK_INT(out[0], '\0');
}

static void expect_einval(const char *app, const char *file, char *out, size_t outsz,
                          const char *what)
{
    reset();
    int rc = duneos_data_path(app, file, out, outsz);
    if (rc != -EINVAL || s_mkdir_calls != 0)
        fprintf(stderr, "  case: %s\n", what);
    CHECK_INT(rc, -EINVAL);
    CHECK_INT(s_mkdir_calls, 0);
    if (out && outsz) CHECK_STR(out, "");
}

static void test_rejects_bad_arguments(void)
{
    char out[64];

    expect_einval(NULL,      "f",         out,  sizeof(out), "app NULL");
    expect_einval("",        "f",         out,  sizeof(out), "app empty");
    expect_einval(".",       "f",         out,  sizeof(out), "app .");
    expect_einval("..",      "f",         out,  sizeof(out), "app ..");
    expect_einval("a/b",     "f",         out,  sizeof(out), "app with /");
    expect_einval("/notes",  "f",         out,  sizeof(out), "app leading /");
    expect_einval("notes/",  NULL,        out,  sizeof(out), "app trailing /");
    expect_einval("notes",   "f",         NULL, sizeof(out), "out NULL");
    expect_einval("notes",   "f",         out,  0,           "outsz 0");
    expect_einval("notes",   "a/b",       out,  sizeof(out), "file with /");
    expect_einval("notes",   "../x",      out,  sizeof(out), "file escaping");
    expect_einval("notes",   "..",        out,  sizeof(out), "file ..");
    expect_einval("notes",   ".",         out,  sizeof(out), "file .");
    expect_einval("notes",   "",          out,  sizeof(out), "file empty");
}

static void test_directory_creation(void)
{
    char out[64];

    reset();
    CHECK_INT(duneos_data_path("notes", "state.bin", out, sizeof(out)), 0);
    CHECK_INT(s_fs_info_calls, 1);
    CHECK_STR(s_fs_info_path, "/data");
    CHECK_INT(s_mkdir_calls, 1);
    CHECK_STR(s_mkdir_path, "/data/notes");

    reset();
    s_mkdir_errno = EEXIST;
    CHECK_INT(duneos_data_path("notes", "state.bin", out, sizeof(out)), 0);
    CHECK_INT(s_mkdir_calls, 1);
    CHECK_INT(s_stat_calls, 1);
    CHECK_STR(out, "/data/notes/state.bin");

    reset();
    s_mkdir_errno = EEXIST;
    s_stat_mode = S_IFREG | 0644;
    CHECK_INT(duneos_data_path("notes", "state.bin", out, sizeof(out)), -ENOTDIR);
    CHECK_STR(out, "");

    reset();
    s_mkdir_errno = ENOSPC;
    CHECK_INT(duneos_data_path("notes", "state.bin", out, sizeof(out)), -ENOSPC);
    CHECK_STR(out, "");

    reset();
    s_mkdir_errno = EIO;
    CHECK_INT(duneos_data_path("notes", NULL, out, sizeof(out)), -EIO);
    CHECK_STR(out, "");

    reset();
    s_fs_info_rc = -ENODEV;
    memset(out, 'x', sizeof(out));
    CHECK_INT(duneos_data_path("notes", "state.bin", out, sizeof(out)), -ENODEV);
    CHECK_INT(s_mkdir_calls, 0);
    CHECK_STR(out, "");

    reset();
    s_fs_info_rc = -EIO;
    memset(out, 'x', sizeof(out));
    CHECK_INT(duneos_data_path("notes", "state.bin", out, sizeof(out)), -EIO);
    CHECK_INT(s_mkdir_calls, 0);
    CHECK_STR(out, "");
}

int main(void)
{
    test_builds_paths();
    test_truncation();
    test_rejects_bad_arguments();
    test_directory_creation();
    return t_report("test_data_path");
}
