/*
 * ps — the running apps as BusyBox lists them: PID USER TIME COMMAND, read from /proc.
 * What an app reserves and uses is /proc/<pid>/status (`cat`), not a table of its own.
 */

#include <string.h>
#include <unistd.h>

#include <duneos/bin_args.h>

#include "proc_list.h"
#include "ps_fmt.h"

#define PS_MAX_ARGS  8

static void say(const char *line, int is_error, void *ctx)
{
    (void)ctx;
    int fd = is_error ? STDERR_FILENO : STDOUT_FILENO;
    write(fd, line, strlen(line));
    write(fd, "\n", 1);
}

typedef struct { ps_visit_fn visit; void *ctx; } relay_t;

static int relay(const proc_entry_t *e, void *arg)
{
    relay_t  *r = arg;
    ps_proc_t p = { e->pid, e->name };
    return r->visit(&p, r->ctx);
}

static int each(ps_visit_fn visit, void *ctx)
{
    relay_t r = { visit, ctx };
    return proc_list_each(relay, &r);
}

void app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[PS_MAX_ARGS]; char *cwd;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, PS_MAX_ARGS);
    if (argc == 0) {
        duneos_bin_err("ps", "no arguments received \xe2\x80\x94 command not run");
        duneos_exit(1);
    }

    int rc = ps_run(argc, argv, each, say, NULL);
    if (rc != PS_EXIT_OK) duneos_exit(rc);
}
