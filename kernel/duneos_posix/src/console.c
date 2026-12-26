#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "duneos/sys_backend.h"
#include "duneos/vfs_wait.h"
#include "duneos_posix.h"

#define PATH "/dev/console"

static int con_open(void *ctx, const char *path, int flags, int mode)
{
    (void)ctx;
    (void)flags;
    (void)mode;
    return strcmp(path, PATH) == 0 ? 0 : -ENOENT;
}

static int con_close(void *ctx, int handle)
{
    (void)ctx;
    (void)handle;
    return 0;
}

static ssize_t con_read(void *ctx, int handle, void *buf, size_t n)
{
    (void)ctx;
    (void)handle;
    (void)buf;
    (void)n;
    return 0;
}

static ssize_t con_write(void *ctx, int handle, const void *buf, size_t n)
{
    (void)ctx;
    (void)handle;
    duneos_sys_console_write(buf, n);
    return (ssize_t)n;
}

static int con_stat(void *ctx, const char *path, struct stat *st)
{
    (void)ctx;
    if (strcmp(path, PATH) != 0) return -ENOENT;
    memset(st, 0, sizeof(*st));
    st->st_mode = S_IFCHR | 0666;
    return 0;
}

static int con_fstat(void *ctx, int handle, struct stat *st)
{
    (void)handle;
    return con_stat(ctx, PATH, st);
}

static int con_poll(void *ctx, int handle, uint32_t kinds)
{
    (void)ctx;
    (void)handle;
    return (int)(kinds & (DUNEOS_VFS_WAIT_READ | DUNEOS_VFS_WAIT_WRITE));
}

const duneos_vfs_backend_t duneos_posix_console = {
    .name = "console", .whole_path = true, .open = con_open, .close = con_close, .read = con_read,
    .write = con_write, .stat = con_stat, .fstat = con_fstat, .poll = con_poll,
};

void duneos_posix_stdio_open(void)
{
    (void)open(PATH, O_RDONLY);
    (void)open(PATH, O_WRONLY);
    (void)open(PATH, O_WRONLY);
}

/* One write, so no other writer comes in the middle of the line. */
void duneos_sys_console_error(const char *tag, const char *line)
{
    char out[256];
    int n = snprintf(out, sizeof(out), "E %s: %s", tag, line);
    if (n > 0) duneos_sys_console_write(out, (size_t)n < sizeof(out) ? (size_t)n : sizeof(out) - 1u);
}
