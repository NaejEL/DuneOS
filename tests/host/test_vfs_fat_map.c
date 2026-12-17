/*
 * The FatFS-to-POSIX translations of the native FAT backend (VFS-NATIVE-01 S4):
 * what vfs_fat.c hands the libc is what esp_vfs_fat handed it.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <time.h>

#include "tassert.h"
#include "ff.h"
#include "vfs_fat_map.h"

static void test_errno(void)
{
    CHECK_INT(duneos_fat_errno(FR_OK), 0);
    CHECK_INT(duneos_fat_errno(FR_DISK_ERR), -EIO);
    CHECK_INT(duneos_fat_errno(FR_INT_ERR), -EIO);
    CHECK_INT(duneos_fat_errno(FR_NOT_READY), -ENODEV);
    CHECK_INT(duneos_fat_errno(FR_NO_FILE), -ENOENT);
    CHECK_INT(duneos_fat_errno(FR_NO_PATH), -ENOENT);
    CHECK_INT(duneos_fat_errno(FR_INVALID_NAME), -EINVAL);
    CHECK_INT(duneos_fat_errno(FR_DENIED), -EACCES);
    CHECK_INT(duneos_fat_errno(FR_EXIST), -EEXIST);
    CHECK_INT(duneos_fat_errno(FR_INVALID_OBJECT), -EBADF);
    CHECK_INT(duneos_fat_errno(FR_WRITE_PROTECTED), -EACCES);
    CHECK_INT(duneos_fat_errno(FR_INVALID_DRIVE), -ENXIO);
    CHECK_INT(duneos_fat_errno(FR_NOT_ENABLED), -ENODEV);
    CHECK_INT(duneos_fat_errno(FR_NO_FILESYSTEM), -ENODEV);
    CHECK_INT(duneos_fat_errno(FR_MKFS_ABORTED), -EINTR);
    CHECK_INT(duneos_fat_errno(FR_TIMEOUT), -ETIMEDOUT);
    CHECK_INT(duneos_fat_errno(FR_LOCKED), -EACCES);
    CHECK_INT(duneos_fat_errno(FR_NOT_ENOUGH_CORE), -ENOMEM);
    CHECK_INT(duneos_fat_errno(FR_TOO_MANY_OPEN_FILES), -ENFILE);
    CHECK_INT(duneos_fat_errno(FR_INVALID_PARAMETER), -EINVAL);
    CHECK_INT(duneos_fat_errno(999), -ENOTSUP);
}

static void test_open_mode(void)
{
    CHECK_INT(duneos_fat_open_mode(O_RDONLY), FA_READ | FA_OPEN_EXISTING);
    CHECK_INT(duneos_fat_open_mode(O_WRONLY), FA_WRITE | FA_OPEN_EXISTING);
    CHECK_INT(duneos_fat_open_mode(O_RDWR), FA_READ | FA_WRITE | FA_OPEN_EXISTING);
    CHECK_INT(duneos_fat_open_mode(O_WRONLY | O_CREAT), FA_WRITE | FA_OPEN_ALWAYS);
    CHECK_INT(duneos_fat_open_mode(O_WRONLY | O_CREAT | O_TRUNC), FA_WRITE | FA_CREATE_ALWAYS);
    CHECK_INT(duneos_fat_open_mode(O_WRONLY | O_CREAT | O_EXCL), FA_WRITE | FA_CREATE_NEW);
    CHECK_INT(duneos_fat_open_mode(O_WRONLY | O_CREAT | O_EXCL | O_TRUNC), FA_WRITE | FA_CREATE_NEW);
    CHECK_INT(duneos_fat_open_mode(O_WRONLY | O_APPEND), FA_WRITE | FA_OPEN_ALWAYS);
    CHECK_INT(duneos_fat_open_mode(O_WRONLY | O_TRUNC), FA_WRITE | FA_OPEN_EXISTING);
}

static void test_stat(void)
{
    setenv("TZ", "UTC", 1);
    tzset();

    /* 2024-03-05 13:46:42: FAT year counts from 1980, seconds in steps of two. */
    unsigned fdate = ((2024 - 1980) << 9) | (3 << 5) | 5;
    unsigned ftime = (13 << 11) | (46 << 5) | 21;
    struct stat st;
    duneos_fat_fill_stat(&st, 1234, 0, fdate, ftime);
    CHECK(S_ISREG(st.st_mode));
    CHECK_INT(st.st_mode & 0777, 0777);
    CHECK_INT(st.st_size, 1234);
    CHECK_INT(st.st_mtime, 1709646402);
    CHECK_INT(st.st_atime, 0);
    CHECK_INT(st.st_ctime, 0);

    duneos_fat_fill_stat(&st, 0, AM_DIR, fdate, ftime);
    CHECK(S_ISDIR(st.st_mode));
    duneos_fat_fill_stat(&st, 5, AM_RDO, fdate, ftime);
    CHECK(S_ISREG(st.st_mode));

    duneos_fat_fill_stat_root(&st);
    CHECK(S_ISDIR(st.st_mode));
    CHECK_INT(st.st_mtime, 0);

    duneos_fat_fill_stat_open(&st, 77);
    CHECK(S_ISREG(st.st_mode));
    CHECK_INT(st.st_size, 77);
    CHECK_INT(st.st_mtime, 0);
}

static void test_alloc_unit(void)
{
    CHECK_INT(duneos_fat_alloc_unit(512, 16 * 1024), 16 * 1024);
    CHECK_INT(duneos_fat_alloc_unit(512, 100), 512);
    CHECK_INT(duneos_fat_alloc_unit(512, 1024 * 1024), 512 * 128);
    CHECK_INT(duneos_fat_alloc_unit(4096, 16 * 1024), 16 * 1024);
}

int main(void)
{
    test_errno();
    test_open_mode();
    test_stat();
    test_alloc_unit();
    return t_report("test_vfs_fat_map");
}
