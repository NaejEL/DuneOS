#include "vfs_fat_map.h"

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <string.h>
#include <time.h>

#include "ff.h"

#define FAT_MAX_SECTORS_PER_UNIT 128u

int duneos_fat_errno(int fr)
{
    switch (fr) {
    case FR_OK:                  return 0;
    case FR_DISK_ERR:            return -EIO;
    case FR_INT_ERR:             return -EIO;
    case FR_NOT_READY:           return -ENODEV;
    case FR_NO_FILE:             return -ENOENT;
    case FR_NO_PATH:             return -ENOENT;
    case FR_INVALID_NAME:        return -EINVAL;
    case FR_DENIED:              return -EACCES;
    case FR_EXIST:               return -EEXIST;
    case FR_INVALID_OBJECT:      return -EBADF;
    case FR_WRITE_PROTECTED:     return -EACCES;
    case FR_INVALID_DRIVE:       return -ENXIO;
    case FR_NOT_ENABLED:         return -ENODEV;
    case FR_NO_FILESYSTEM:       return -ENODEV;
    case FR_MKFS_ABORTED:        return -EINTR;
    case FR_TIMEOUT:             return -ETIMEDOUT;
    case FR_LOCKED:              return -EACCES;
    case FR_NOT_ENOUGH_CORE:     return -ENOMEM;
    case FR_TOO_MANY_OPEN_FILES: return -ENFILE;
    case FR_INVALID_PARAMETER:   return -EINVAL;
    }
    return -ENOTSUP;
}

unsigned duneos_fat_open_mode(int m)
{
    unsigned res = 0;
    int acc = m & O_ACCMODE;
    if (acc == O_RDONLY)      res |= FA_READ;
    else if (acc == O_WRONLY) res |= FA_WRITE;
    else if (acc == O_RDWR)   res |= FA_READ | FA_WRITE;

    if ((m & O_CREAT) && (m & O_EXCL))        res |= FA_CREATE_NEW;
    else if ((m & O_CREAT) && (m & O_TRUNC))  res |= FA_CREATE_ALWAYS;
    else if ((m & O_APPEND) || (m & O_CREAT)) res |= FA_OPEN_ALWAYS;
    else                                      res |= FA_OPEN_EXISTING;
    return res;
}

static mode_t mode_of(bool dir)
{
    return S_IRWXU | S_IRWXG | S_IRWXO | (dir ? S_IFDIR : S_IFREG);
}

void duneos_fat_fill_stat(struct stat *st, uint64_t size, unsigned attrib,
                          unsigned fdate, unsigned ftime)
{
    memset(st, 0, sizeof(*st));
    st->st_size = (off_t)size;
    st->st_mode = mode_of((attrib & AM_DIR) != 0);

    struct tm tm = {
        .tm_mday  = (int)(fdate & 0x1f),
        .tm_mon   = (int)((fdate >> 5) & 0xf) - 1,
        .tm_year  = (int)((fdate >> 9) & 0x7f) + 80,
        .tm_sec   = (int)(ftime & 0x1f) * 2,
        .tm_min   = (int)((ftime >> 5) & 0x3f),
        .tm_hour  = (int)((ftime >> 11) & 0x1f),
        .tm_isdst = -1,
    };
    st->st_mtime = mktime(&tm);
}

void duneos_fat_fill_stat_open(struct stat *st, uint64_t size)
{
    memset(st, 0, sizeof(*st));
    st->st_size = (off_t)size;
    st->st_mode = mode_of(false);
}

void duneos_fat_fill_stat_root(struct stat *st)
{
    memset(st, 0, sizeof(*st));
    st->st_mode = mode_of(true);
}

uint32_t duneos_fat_alloc_unit(uint32_t sector_size, uint32_t requested)
{
    uint32_t unit = requested > sector_size ? requested : sector_size;
    uint32_t max = sector_size * FAT_MAX_SECTORS_PER_UNIT;
    return unit < max ? unit : max;
}
