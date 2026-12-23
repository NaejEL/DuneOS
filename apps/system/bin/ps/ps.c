/*
 * ps — the running apps as BusyBox lists them: PID USER TIME COMMAND, read from /proc.
 * What an app reserves and uses is /proc/<pid>/status (`cat`), not a table of its own.
 */

#include <string.h>
#include <unistd.h>

#include <duneos/bin_args.h>

#include "proc_list.h"
#include "ps_fmt.h"

#define PS_MAX_PROCS 16
#define PS_MAX_ARGS  8

static void say(const char *line, int is_error, void *ctx)
{
    (void)ctx;
    int fd = is_error ? STDERR_FILENO : STDOUT_FILENO;
    write(fd, line, strlen(line));
    write(fd, "\n", 1);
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

    proc_entry_t procs[PS_MAX_PROCS];
    ps_proc_t    view[PS_MAX_PROCS];
    int n = proc_list_read(procs, PS_MAX_PROCS);
    if (n < 0) {
        duneos_bin_err("ps", "/proc: cannot list processes");
        duneos_exit(1);
    }
    for (int i = 0; i < n; i++) {
        view[i].pid  = procs[i].pid;
        view[i].name = procs[i].name;
    }

    int rc = ps_run(argc, argv, view, n, say, NULL);
    if (rc != PS_EXIT_OK) duneos_exit(rc);
}
