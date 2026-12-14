/* Host stand-in for ESP-IDF's esp_vfs.h: only what vfs_tmp.c registers. */
#ifndef HOST_STUB_ESP_VFS_H
#define HOST_STUB_ESP_VFS_H

#include <dirent.h>
#include <stdarg.h>
#include <sys/stat.h>
#include <sys/types.h>

#define ESP_VFS_FLAG_DEFAULT 0

typedef struct {
    int      flags;
    int      (*open)(const char *, int, int);
    int      (*close)(int);
    ssize_t  (*read)(int, void *, size_t);
    ssize_t  (*write)(int, const void *, size_t);
    off_t    (*lseek)(int, off_t, int);
    int      (*fstat)(int, struct stat *);
    int      (*ioctl)(int, int, va_list);
    int      (*stat)(const char *, struct stat *);
    int      (*unlink)(const char *);
    int      (*rename)(const char *, const char *);
    int      (*mkdir)(const char *, mode_t);
    int      (*rmdir)(const char *);
    DIR     *(*opendir)(const char *);
    struct dirent *(*readdir)(DIR *);
    int      (*closedir)(DIR *);
} esp_vfs_t;

int esp_vfs_register(const char *base_path, const esp_vfs_t *vfs, void *ctx);

#endif
