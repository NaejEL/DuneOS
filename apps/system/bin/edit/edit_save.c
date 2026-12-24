/*
 * edit_save — see edit_save.h.
 *
 * At every step of the sequence a crash leaves <path> with the old or the new
 * complete text, or <path>.tmp with the new complete text:
 *   open tmp, write tmp   <path> is still the old text
 *   close tmp             tmp is complete
 *   rename tmp -> path    the new text is at <path> (LittleFS replaces in one step)
 *   FAT: unlink path      tmp is the only copy
 *        rename tmp -> path
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "edit_save.h"

static int write_all(const edit_fs_t *fs, int fd, const char *p, size_t n)
{
    while (n > 0) {
        size_t want = n < EDIT_SAVE_CHUNK ? n : EDIT_SAVE_CHUNK;
        int w = fs->write(fs->ctx, fd, p, want);
        if (w < 0) return w;
        if ((size_t)w != want) return -ENOSPC;
        p += want;
        n -= want;
    }
    return 0;
}

int edit_save(const edit_fs_t *fs, const char *path,
              const char *a, size_t na, const char *b, size_t nb, int *tmp_kept)
{
    char tmp[EDIT_SAVE_PATH_MAX];
    if (tmp_kept) *tmp_kept = 0;
    if (snprintf(tmp, sizeof(tmp), "%s.tmp", path) >= (int)sizeof(tmp)) return -ENAMETOOLONG;

    int fd = fs->open_w(fs->ctx, tmp);
    if (fd < 0) return fd;

    int rc = write_all(fs, fd, a, na);
    if (rc == 0) rc = write_all(fs, fd, b, nb);
    int crc = fs->close(fs->ctx, fd);
    if (rc == 0) rc = crc;
    if (rc != 0) {
        fs->unlink(fs->ctx, tmp);
        return rc;
    }

    rc = fs->rename(fs->ctx, tmp, path);
    if (rc == -EEXIST) {
        rc = fs->unlink(fs->ctx, path);
        if (rc != 0) {
            fs->unlink(fs->ctx, tmp);
            return rc;
        }
        rc = fs->rename(fs->ctx, tmp, path);
        if (rc != 0 && tmp_kept) *tmp_kept = 1;
        return rc;
    }
    if (rc != 0) fs->unlink(fs->ctx, tmp);
    return rc;
}
