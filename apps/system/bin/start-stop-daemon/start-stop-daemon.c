/*
 * start-stop-daemon — BusyBox's applet, the one subset DuneOS keeps: `-S -b -x PATH
 * [-- ARGS...]` starts PATH detached for this boot. The program has no terminal and its
 * output goes nowhere; started again while it runs, it is refused with its pid.
 * Services of every boot are `init.yaml`'s.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <duneos/bin_args.h>

#include "../../shell_core/shell_exec_args.h"
#include "../../shell_core/shell_run_path.h"
#include "../ps/proc_list.h"
#include "ssd_cli.h"

extern int duneos_supervisor_launch(const char *path);

#define SSD_MAX_ARGS   16
#define SSD_PATH_MAX   256
#define EXEC_ARGS_PATH "/tmp/.exec_args"

static int s_fd = -1;

static int io_open(void *ctx)
{
    (void)ctx;
    s_fd = open(EXEC_ARGS_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    return s_fd;
}

static ssize_t io_write(void *ctx, const char *d, size_t n)
{
    (void)ctx;
    return write(s_fd, d, n);
}

static int io_close(void *ctx)
{
    (void)ctx;
    int fd = s_fd;
    s_fd = -1;
    return fd < 0 ? 0 : close(fd);
}

static void io_remove(void *ctx)
{
    (void)ctx;
    if (s_fd >= 0) { close(s_fd); s_fd = -1; }
    unlink(EXEC_ARGS_PATH);
}

static void say(const char *line)
{
    for (const char *e; (e = strchr(line, '\n')) != NULL; line = e + 1) {
        write(STDERR_FILENO, line, (size_t)(e - line));
        write(STDERR_FILENO, "\r\n", 2);
    }
    write(STDERR_FILENO, line, strlen(line));
    write(STDERR_FILENO, "\r\n", 2);
}

typedef struct { const char *name; int pid; } find_t;

static int find_running(const proc_entry_t *e, void *ctx)
{
    find_t *f = ctx;
    if (strcmp(e->name, f->name) != 0) return 0;
    f->pid = e->pid;
    return 1;
}

static int file_exists(void *ctx, const char *path)
{
    struct stat st;
    (void)ctx;
    return stat(path, &st) == 0;
}

/* The file the program is started from: `.dap` added when missing; a bare name is looked
 * up in $PATH, as the shell does, and a path with a `/` is taken from the cwd. 0, or -1
 * when it is nowhere or does not fit. */
static int full_path(const char *exec, const char *cwd, char *out, size_t n)
{
    if (!strchr(exec, '/'))
        return shell_run_resolve(exec, getenv("PATH"), out, n, file_exists, NULL) == 1 ? 0 : -1;
    size_t len = strlen(exec);
    int has_ext = len >= 4 && strcmp(exec + len - 4, ".dap") == 0;
    const char *dir = exec[0] == '/' ? "" : cwd && cwd[0] ? cwd : "/";
    const char *sep = exec[0] == '/' || strcmp(dir, "/") == 0 ? "" : "/";
    int w = snprintf(out, n, "%s%s%s%s", dir, sep, exec, has_ext ? "" : ".dap");
    return w < 0 || (size_t)w >= n ? -1 : 0;
}

void app_main(void)
{
    char  buf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[SSD_MAX_ARGS + 6];
    char *cwd = NULL;
    int   argc = duneos_bin_args(buf, sizeof(buf), &cwd, argv, SSD_MAX_ARGS + 6);
    if (argc == 0) {
        duneos_bin_err("start-stop-daemon", "no arguments received \xe2\x80\x94 command not run");
        duneos_exit(1);
    }

    ssd_req_t req;
    char      msg[160];
    if (ssd_parse(argc, argv, &req, msg, sizeof(msg)) != 0) {
        say(msg);
        duneos_exit(1);
    }

    char path[SSD_PATH_MAX];
    struct stat st;
    if (full_path(req.exec, cwd, path, sizeof(path)) != 0 || stat(path, &st) != 0) {
        snprintf(msg, sizeof(msg), "%s: not found", req.exec);
        duneos_bin_err("start-stop-daemon", msg);
        duneos_exit(1);
    }

    char   name[64];
    find_t f = { name, 0 };
    ssd_name(req.exec, name, sizeof(name));
    proc_list_each(find_running, &f);
    if (f.pid) {
        ssd_running_msg(req.exec, f.pid, msg, sizeof(msg));
        say(msg);
        duneos_exit(1);
    }

    char *pargv[SSD_MAX_ARGS + 2];
    int   pargc = 0;
    pargv[pargc++] = name;
    for (int i = 0; i < req.nargs && pargc < SSD_MAX_ARGS + 1; i++) pargv[pargc++] = req.args[i];

    static const exec_args_io_t io = { io_open, io_write, io_close, io_remove, NULL };
    int rc = exec_args_write(&io, cwd && cwd[0] ? cwd : "/", pargc, pargv);
    if (rc != 0 || duneos_supervisor_launch(path) != 0) {
        snprintf(msg, sizeof(msg), "cannot start %s", req.exec);
        duneos_bin_err("start-stop-daemon", msg);
        duneos_exit(1);
    }
}
