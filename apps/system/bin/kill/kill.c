/*
 * kill — stop running apps by the name `ps` shows (PROC-01).
 *
 * Same semantics as `stop`: the app is not relaunched whatever its restart policy,
 * and `start <name>` brings it back. The texts live in kill_cli.c, which the host
 * suite tests; this file only talks to the supervisor.
 */

#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <duneos/bin_args.h>

#include "kill_cli.h"

extern int  duneos_supervisor_stop_by_name(const char *name);
extern void duneos_exit(int code);

#define KILL_MAX_ARGS 16

static void say(const char *line, int is_error, void *ctx)
{
    (void)ctx;
    int fd = is_error ? STDERR_FILENO : STDOUT_FILENO;
    write(fd, line, strlen(line));
    write(fd, "\r\n", 2);
}

void app_main(void)
{
    char buf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[KILL_MAX_ARGS]; char *cwd;
    int argc = duneos_bin_args(buf, sizeof(buf), &cwd, argv, KILL_MAX_ARGS);

    int rc = kill_cli_run(argc, argv, duneos_supervisor_stop_by_name, say, NULL);
    if (rc != KILL_EXIT_OK) duneos_exit(rc);
}
