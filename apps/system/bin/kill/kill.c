/*
 * kill — send a signal to a running app by the pid `ps` shows. The texts and the
 * argument rules live in kill_cli.c, which the host suite tests; this file only talks
 * to the supervisor.
 */

#include <string.h>
#include <unistd.h>

#include <duneos/bin_args.h>

#include "kill_cli.h"

extern int duneos_supervisor_signal_pid(int pid, int sig);

#define KILL_MAX_ARGS 16

static void say(const char *line, int is_error, void *ctx)
{
    (void)ctx;
    int fd = is_error ? STDERR_FILENO : STDOUT_FILENO;
    write(fd, line, strlen(line));
    write(fd, "\n", 1);
}

void app_main(void)
{
    char buf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[KILL_MAX_ARGS]; char *cwd;
    int argc = duneos_bin_args(buf, sizeof(buf), &cwd, argv, KILL_MAX_ARGS);

    int rc = kill_cli_run(argc, argv, duneos_supervisor_signal_pid, say, NULL);
    if (rc != KILL_EXIT_OK) duneos_exit(rc);
}
