#include "duneos/xym_posix.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static ssize_t default_write(int fd, const void *buf, size_t n) { return write(fd, buf, n); }
static int     default_close(int fd) { return close(fd); }
static int     default_rename(const char *a, const char *b) { return rename(a, b); }

void xym_posix_init(xym_posix_t *p, const char *base, int overwrite)
{
    memset(p, 0, sizeof(*p));
    p->base = base;
    p->overwrite = overwrite;
    p->fd = -1;
    p->sys_write = default_write;
    p->sys_close = default_close;
    p->sys_rename = default_rename;
}

static int make_folders(char *path, size_t from)
{
    for (size_t i = from; path[i]; i++) {
        if (path[i] != '/' || i == from) continue;
        path[i] = '\0';
        int rc = mkdir(path, 0755);
        int err = errno;
        path[i] = '/';
        if (rc != 0 && err != EEXIST) return -err;
    }
    return 0;
}

static int px_open_(xym_posix_t *p, const char *name);

static int px_open(void *ctx, const char *name, int64_t size)
{
    (void)size;
    xym_posix_t *p = ctx;
    p->last_error = px_open_(p, name);
    return p->last_error;
}

static int px_open_(xym_posix_t *p, const char *name)
{
    int n = p->base ? snprintf(p->final_path, sizeof(p->final_path), "%s/%s", p->base, name)
                    : snprintf(p->final_path, sizeof(p->final_path), "%s", name);
    if (n <= 0 || n >= (int)sizeof(p->final_path) - 1) return -ENAMETOOLONG;

    if (stat(p->final_path, &p->st) == 0) {
        if (S_ISDIR(p->st.st_mode)) return -EISDIR;
        if (!p->overwrite) return -EEXIST;
    }
    int rc = make_folders(p->final_path, p->base ? strlen(p->base) + 1 : 0);
    if (rc != 0) return rc;

    snprintf(p->tmp_path, sizeof(p->tmp_path), "%s.part", p->final_path);
    p->fd = open(p->tmp_path, O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (p->fd >= 0) return 0;
    return errno == EEXIST ? -EBUSY : -errno;
}

static int px_write_(xym_posix_t *p, const uint8_t *buf, size_t n)
{
    while (n) {
        ssize_t w = p->sys_write(p->fd, buf, n);
        if (w < 0) return errno ? -errno : -EIO;
        if (w == 0) return -ENOSPC;
        buf += w;
        n -= (size_t)w;
    }
    return 0;
}

static int px_write(void *ctx, const uint8_t *buf, size_t n)
{
    xym_posix_t *p = ctx;
    p->last_error = px_write_(p, buf, n);
    return p->last_error;
}

static void px_abort(void *ctx)
{
    xym_posix_t *p = ctx;
    if (p->fd >= 0) p->sys_close(p->fd);
    p->fd = -1;
    unlink(p->tmp_path);
}

static int px_commit_(xym_posix_t *p)
{
    int rc = p->sys_close(p->fd);
    int err = errno;
    p->fd = -1;
    if (rc != 0) {
        unlink(p->tmp_path);
        return err ? -err : -EIO;
    }
    /* A FAT rename will not replace: the old file goes just before the new one takes its name. */
    unlink(p->final_path);
    if (p->sys_rename(p->tmp_path, p->final_path) != 0) {
        err = errno;
        p->kept = 1;
        return -err;
    }
    return 0;
}

static int px_commit(void *ctx)
{
    xym_posix_t *p = ctx;
    p->last_error = px_commit_(p);
    return p->last_error;
}

xym_file_t xym_posix_file(xym_posix_t *p)
{
    xym_file_t f = { .ctx = p, .open = px_open, .write = px_write, .commit = px_commit, .abort = px_abort };
    return f;
}
