#pragma once

/*
 * The file side of the receiver over POSIX calls: a temporary `<name>.part` (created with O_EXCL: an existing one is never truncated, open() answers -EBUSY) in the final
 * folder, taken to its name only by commit(). The two system hooks exist so the host
 * suite can fail a write or a close.
 */

#include <stddef.h>
#include <sys/stat.h>
#include <sys/types.h>

#include "duneos/xymodem.h"

#define XYM_PATH_MAX 256

typedef struct {
    const char *base;        /* folder the names are relative to; NULL: names are used as given */
    int         overwrite;   /* replace an existing file */
    int         fd;
    int         last_error;   /* the last failure, -errno: what to tell the operator */
    int         kept;         /* the data stays in tmp_path: the rename failed after the old file went */
    char        final_path[XYM_PATH_MAX];
    char        tmp_path[XYM_PATH_MAX + 8];
    struct stat st;           /* scratch, so the receiver's stack stays small */
    ssize_t   (*sys_write)(int fd, const void *buf, size_t n);
    int       (*sys_close)(int fd);
    int       (*sys_rename)(const char *from, const char *to);
} xym_posix_t;

void xym_posix_init(xym_posix_t *p, const char *base, int overwrite);
xym_file_t xym_posix_file(xym_posix_t *p);
