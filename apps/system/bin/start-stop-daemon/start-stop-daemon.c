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

#include "../../shell_core/shell_run_path.h"
#include "../ps/proc_list.h"
#include "ssd_cli.h"

extern int duneos_supervisor_launch(const char *path);

#define SSD_MAX_ARGS   16
#define SSD_PATH_MAX   256
#ifndef EXEC_ARGS_PATH
#define EXEC_ARGS_PATH "/tmp/.exec_args"
#endif

static void refuse(const char *line)
{
    write(STDERR_FILENO, line, strlen(line));
    write(STDERR_FILENO, "\r\n", 2);
    duneos_exit(1);
}

static void fail(const char *fmt, const char *what)
{
    char msg[160];
    snprintf(msg, sizeof(msg), fmt, what);
    duneos_bin_err("start-stop-daemon", msg);
    duneos_exit(1);
}

__attribute__((noinline)) static int put(int fd, const char *s)
{
    size_t n = strlen(s);
    return write(fd, s, n) == (ssize_t)n && write(fd, "\n", 1) == 1 ? 0 : -1;
}

/* The file duneos_bin_args reads in the started program: cwd, argc, argv, a line each.
 * Removed when any write fails, so the program never starts on a half file. */
static int write_args(const char *cwd, int argc, char **argv)
{
    char num[12];
    int  fd = open(EXEC_ARGS_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;
    snprintf(num, sizeof(num), "%d", argc);
    int rc = put(fd, cwd) | put(fd, num);
    for (int i = 0; i < argc; i++) rc |= put(fd, argv[i]);
    rc |= close(fd);
    if (rc) unlink(EXEC_ARGS_PATH);
    return rc;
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

/* getenv("PATH") without getenv: the libc one takes a lock and drags in the mutex stubs,
 * a third of a flash block for a lookup this small. */
static const char *env_path(void)
{
    extern char **environ;
    for (char **e = environ; e && *e; e++)
        if (strncmp(*e, "PATH=", 5) == 0) return *e + 5;
    return NULL;
}

/* The file the program is started from: `.dap` added when missing; a bare name is looked
 * up in $PATH, as the shell does, and a path with a `/` is taken from the cwd. 0, or -1
 * when it is nowhere or does not fit. */
static int full_path(const char *exec, const char *cwd, char *out, size_t n)
{
    size_t      len = strlen(exec);
    const char *ext = len >= 4 && strcmp(exec + len - 4, ".dap") == 0 ? "" : ".dap";
    if (!strchr(exec, '/')) {
        char name[128];
        if ((size_t)snprintf(name, sizeof(name), "%s%s", exec, ext) >= sizeof(name)) return -1;
        return shell_path_find(env_path(), name, out, n, file_exists, NULL) == 1 ? 0 : -1;
    }
    const char *dir = exec[0] == '/' ? "" : cwd && cwd[0] ? cwd : "/";
    const char *sep = exec[0] == '/' || strcmp(dir, "/") == 0 ? "" : "/";
    return (size_t)snprintf(out, n, "%s%s%s%s", dir, sep, exec, ext) >= n ? -1 : 0;
}

void app_main(void)
{
    char  buf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[SSD_MAX_ARGS + 6];
    char *cwd = NULL;
    int   argc = duneos_bin_args(buf, sizeof(buf), &cwd, argv, SSD_MAX_ARGS + 6);
    if (argc == 0) fail("%s", "no arguments received \xe2\x80\x94 command not run");

    ssd_req_t req;
    char      msg[160];
    if (ssd_parse(argc, argv, &req, msg, sizeof(msg)) != 0) refuse(msg);

    char path[SSD_PATH_MAX];
    if (full_path(req.exec, cwd, path, sizeof(path)) != 0 || !file_exists(NULL, path))
        fail("%s: not found", req.exec);

    char   name[64];
    find_t f = { name, 0 };
    ssd_name(req.exec, name, sizeof(name));
    proc_list_each(find_running, &f);
    if (f.pid) {
        ssd_running_msg(req.exec, f.pid, msg, sizeof(msg));
        refuse(msg);
    }

    char *pargv[SSD_MAX_ARGS + 2];
    int   pargc = 0;
    pargv[pargc++] = name;
    for (int i = 0; i < req.nargs && pargc < SSD_MAX_ARGS + 1; i++) pargv[pargc++] = req.args[i];

    if (write_args(cwd && cwd[0] ? cwd : "/", pargc, pargv) != 0 || duneos_supervisor_launch(path) != 0)
        fail("cannot start %s", req.exec);
}
