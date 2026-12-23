#pragma once

/*
 * edit_save — write a buffer over a file so that no crash loses it.
 *
 * The filesystem is a seam (the same shape as lm_fs_t in the launcher) so the
 * sequence can be driven against a fake that dies after any call. Every call
 * returns 0 / a count, or -errno.
 */

#include <stddef.h>

typedef struct {
    void *ctx;
    int (*open_w)(void *ctx, const char *path);                      /* create/truncate: fd or -errno */
    int (*write)(void *ctx, int fd, const void *p, size_t n);        /* bytes written or -errno       */
    int (*close)(void *ctx, int fd);
    int (*rename)(void *ctx, const char *from, const char *to);
    int (*unlink)(void *ctx, const char *path);
} edit_fs_t;

#define EDIT_SAVE_PATH_MAX  256
#define EDIT_SAVE_CHUNK     4096

/*
 * Write a then b to "<path>.tmp", then make it <path>. 0, or the -errno of the
 * step that failed, with the original untouched and the temp file removed.
 *
 * The one exception: FAT refuses to rename onto an existing file, so <path> is
 * unlinked first, and if the rename after that fails the complete new text is
 * only in "<path>.tmp": it is kept and *tmp_kept is set to 1 (it may be NULL).
 */
int edit_save(const edit_fs_t *fs, const char *path,
              const char *a, size_t na, const char *b, size_t nb, int *tmp_kept);
