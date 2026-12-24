/*
 * wget — fetch one http:// URL (BusyBox wget subset).
 *
 *   wget [-q] [-O <file>|-O -] [-T <sec>] <url>
 *
 * Exit 0 for a 2xx answer, 1 for anything else. The flags, the file name and the exit
 * mapping are in wget_cli.c (host-tested); the transfer is the SDK's httpc.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <duneos/bin_args.h>
#include "duneos/httpc.h"
#include "duneos/libdune.h"

#include "wget_cli.h"

#define MAX_ARGS 12
#define WG_PATH_CAP 256

static int e_get(void *ctx, const char *url, int timeout_ms, wg_body_fn fn, void *fn_ctx, int *status)
{
    (void)ctx;
    return httpc_get(url, timeout_ms, fn, fn_ctx, status);
}

static const char *s_cwd = "";

static void resolve(const char *path, char *out, int cap)
{
    duneos_bin_resolve(path, s_cwd, out, cap);
}

static int e_open(void *ctx, const char *path)
{
    (void)ctx;
    char full[WG_PATH_CAP];
    resolve(path, full, sizeof(full));
    int fd = open(full, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    return fd < 0 ? -(errno ? errno : EIO) : fd;
}

static int e_write(void *ctx, int fd, const void *data, size_t len)
{
    (void)ctx;
    const char *p = data;
    while (len > 0) {
        ssize_t n = write(fd, p, len);
        if (n <= 0) return -EIO;
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

static void e_close(void *ctx, int fd)
{
    (void)ctx;
    close(fd);
}

static void e_remove(void *ctx, const char *path)
{
    (void)ctx;
    char full[WG_PATH_CAP];
    resolve(path, full, sizeof(full));
    unlink(full);
}

static void e_out(void *ctx, const void *data, size_t len)
{
    (void)ctx;
    write(STDOUT_FILENO, data, len);
}

static void e_err(void *ctx, const char *line)
{
    (void)ctx;
    write(STDERR_FILENO, line, strlen(line));
    write(STDERR_FILENO, "\r\n", 2);
}

void app_main(void)
{
    char abuf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[MAX_ARGS];
    char *cwd;
    int argc = duneos_bin_args(abuf, sizeof(abuf), &cwd, argv, MAX_ARGS);

    s_cwd = cwd ? cwd : "";
    wg_opts_t o;
    if (wg_parse(argc, argv, &o) != 0) {
        if (o.bad) duneos_bin_badopt("wget", o.bad, WG_USAGE);
        else e_err(NULL, WG_USAGE);
        duneos_exit(1);
    }
    const wg_env_t env = { .get = e_get, .open_out = e_open, .write_out = e_write,
                           .close_out = e_close, .remove_out = e_remove, .out = e_out, .err = e_err };
    int code = wg_run(&o, &env);
    if (code != 0) duneos_exit(code);
}
