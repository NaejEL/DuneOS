/*
 * libdune/src/libdune_share.c — duneos_share_path() and duneos_share_dir(),
 * compiled from the shipped source. stat() is the only call they make; it is
 * stubbed here over a small table of paths so each case sets what the SD and
 * the flash hold. No malloc, calloc or realloc is defined: the Makefile rule
 * also refuses an object that references one.
 */

#define _XOPEN_SOURCE 700  /* S_IFDIR / S_IFREG for the stat() stub */

#include <errno.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>

#define DUNEOS_APP_NAME "alpha"
#include "duneos/libdune.h"
#include "tassert.h"

#define MAX_NODES 8

static struct { char path[96]; mode_t mode; } s_node[MAX_NODES];
static int s_nodes;
static int s_sd_errno;
static int s_stat_calls;

int stat(const char *path, struct stat *st)
{
    s_stat_calls++;
    if (s_sd_errno && strncmp(path, "/sd/", 4) == 0) {
        errno = s_sd_errno;
        return -1;
    }
    for (int i = 0; i < s_nodes; i++) {
        if (strcmp(s_node[i].path, path) == 0) {
            memset(st, 0, sizeof(*st));
            st->st_mode = s_node[i].mode;
            return 0;
        }
    }
    errno = ENOENT;
    return -1;
}

static void reset(void)
{
    s_nodes = 0;
    s_sd_errno = 0;
    s_stat_calls = 0;
}

static void add(const char *path, mode_t mode)
{
    snprintf(s_node[s_nodes].path, sizeof(s_node[s_nodes].path), "%s", path);
    s_node[s_nodes].mode = mode;
    s_nodes++;
}

#define SD_FILE    "/sd/share/alpha/a.txt"
#define FLASH_FILE "/share/alpha/a.txt"

static void test_search_order(void)
{
    char out[64];

    reset();
    add(SD_FILE, S_IFREG | 0644);
    add(FLASH_FILE, S_IFREG | 0644);
    memset(out, 'x', sizeof(out));
    CHECK_INT(duneos_share_path("alpha", "a.txt", out, sizeof(out)), 0);
    CHECK_STR(out, SD_FILE);

    reset();
    add(FLASH_FILE, S_IFREG | 0644);
    CHECK_INT(duneos_share_path("alpha", "a.txt", out, sizeof(out)), 0);
    CHECK_STR(out, FLASH_FILE);

    reset();
    memset(out, 'x', sizeof(out));
    CHECK_INT(duneos_share_path("alpha", "a.txt", out, sizeof(out)), -ENOENT);
    CHECK_STR(out, "");
}

static void test_sd_failure_falls_through(void)
{
    char out[64];
    static const int errors[] = { ENODEV, EIO };

    for (size_t i = 0; i < sizeof(errors) / sizeof(errors[0]); i++) {
        reset();
        add(SD_FILE, S_IFREG | 0644);
        add(FLASH_FILE, S_IFREG | 0644);
        s_sd_errno = errors[i];
        CHECK_INT(duneos_share_path("alpha", "a.txt", out, sizeof(out)), 0);
        CHECK_STR(out, FLASH_FILE);
    }
}

static void test_directory_is_not_a_match(void)
{
    char out[64];

    reset();
    add(SD_FILE, S_IFDIR | 0755);
    add(FLASH_FILE, S_IFREG | 0644);
    CHECK_INT(duneos_share_path("alpha", "a.txt", out, sizeof(out)), 0);
    CHECK_STR(out, FLASH_FILE);

    reset();
    add(FLASH_FILE, S_IFDIR | 0755);
    CHECK_INT(duneos_share_path("alpha", "a.txt", out, sizeof(out)), -ENOENT);
    CHECK_STR(out, "");
}

static void test_argument_validation(void)
{
    char out[64];

    reset();
    add("/share/a/b.txt", S_IFREG | 0644);
    memset(out, 'x', sizeof(out));
    CHECK_INT(duneos_share_path("a", "b.txt", out, sizeof(out)), 0);
    add("/share/alpha/a/b.txt", S_IFREG | 0644);
    CHECK_INT(duneos_share_path("alpha", "a/b.txt", out, sizeof(out)), 0);
    CHECK_STR(out, "/share/alpha/a/b.txt");

    static const char *const bad_files[] = { "", "/x", "../x", "a//b", "a/./b", "a/", ".", ".." };
    for (size_t i = 0; i < sizeof(bad_files) / sizeof(bad_files[0]); i++) {
        memset(out, 'x', sizeof(out));
        CHECK_INT(duneos_share_path("alpha", bad_files[i], out, sizeof(out)), -EINVAL);
        CHECK_STR(out, "");
    }

    static const char *const bad_apps[] = { "a/b", ".", "..", "", NULL };
    for (size_t i = 0; i < sizeof(bad_apps) / sizeof(bad_apps[0]); i++) {
        memset(out, 'x', sizeof(out));
        CHECK_INT(duneos_share_path(bad_apps[i], "f", out, sizeof(out)), -EINVAL);
        CHECK_STR(out, "");
        CHECK_INT(duneos_share_dir(bad_apps[i], 0, out, sizeof(out)), -EINVAL);
    }
    CHECK_INT(duneos_share_path("alpha", NULL, out, sizeof(out)), -EINVAL);
    CHECK_INT(duneos_share_path("alpha", "f", NULL, sizeof(out)), -EINVAL);
    CHECK_INT(duneos_share_path("alpha", "f", out, 0), -EINVAL);
    CHECK_INT(duneos_share_dir("alpha", -1, out, sizeof(out)), -EINVAL);

    reset();
    CHECK_INT(duneos_share_path("a/b", "f", out, sizeof(out)), -EINVAL);
    CHECK_INT(s_stat_calls, 0);
}

static void test_truncation(void)
{
    const char *longest = "/sd/share/alpha/a.txt";
    size_t exact = strlen(longest) + 1;
    char out[64];

    reset();
    add(FLASH_FILE, S_IFREG | 0644);
    memset(out, 'x', sizeof(out));
    CHECK_INT(duneos_share_path("alpha", "a.txt", out, exact - 1), -ENAMETOOLONG);
    CHECK(memchr(out, '\0', exact - 1) != NULL);
    CHECK_STR(out, "");
    CHECK_INT(s_stat_calls, 0);

    memset(out, 'x', sizeof(out));
    CHECK_INT(duneos_share_path("alpha", "a.txt", out, exact), 0);
    CHECK_STR(out, FLASH_FILE);

    reset();
    add("/share/alpha", S_IFDIR | 0755);
    CHECK_INT(duneos_share_dir("alpha", 0, out, strlen("/sd/share/alpha")), -ENAMETOOLONG);
    CHECK_INT(duneos_share_dir("alpha", 0, out, strlen("/sd/share/alpha") + 1), 0);
}

static void test_dir_listing(void)
{
    char out[64];

    reset();
    add("/sd/share/alpha", S_IFDIR | 0755);
    add("/share/alpha", S_IFDIR | 0755);
    CHECK_INT(duneos_share_dir("alpha", 0, out, sizeof(out)), 0);
    CHECK_STR(out, "/sd/share/alpha");
    CHECK_INT(duneos_share_dir("alpha", 1, out, sizeof(out)), 0);
    CHECK_STR(out, "/share/alpha");
    memset(out, 'x', sizeof(out));
    CHECK_INT(duneos_share_dir("alpha", 2, out, sizeof(out)), -ENOENT);
    CHECK_STR(out, "");

    reset();
    add("/share/alpha", S_IFDIR | 0755);
    CHECK_INT(duneos_share_dir("alpha", 0, out, sizeof(out)), 0);
    CHECK_STR(out, "/share/alpha");
    CHECK_INT(duneos_share_dir("alpha", 1, out, sizeof(out)), -ENOENT);
    CHECK_STR(out, "");

    reset();
    CHECK_INT(duneos_share_dir("alpha", 0, out, sizeof(out)), -ENOENT);
    CHECK_STR(out, "");

    reset();
    add("/sd/share/alpha", S_IFDIR | 0755);
    add("/share/alpha", S_IFDIR | 0755);
    s_sd_errno = EIO;
    CHECK_INT(duneos_share_dir("alpha", 0, out, sizeof(out)), 0);
    CHECK_STR(out, "/share/alpha");
}

static void test_own_name_macros(void)
{
    char out[64];

    reset();
    add(FLASH_FILE, S_IFREG | 0644);
    add("/share/alpha", S_IFDIR | 0755);
    CHECK_INT(DUNEOS_SHARE_PATH("a.txt", out, sizeof(out)), 0);
    CHECK_STR(out, FLASH_FILE);
    CHECK_INT(DUNEOS_SHARE_DIR(0, out, sizeof(out)), 0);
    CHECK_STR(out, "/share/alpha");
}

int main(void)
{
    test_search_order();
    test_sd_failure_falls_through();
    test_directory_is_not_a_match();
    test_argument_validation();
    test_truncation();
    test_dir_listing();
    test_own_name_macros();
    return t_report("test_share_path");
}
