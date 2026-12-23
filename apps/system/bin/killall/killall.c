/*
 * killall — send a signal (TERM by default) to every running app of a name. A service
 * with a restart policy is relaunched as after any exit; `stop NAME` ends it for good.
 */

#include <string.h>
#include <unistd.h>

#include <duneos/bin_args.h>

#include "../kill/kill_cli.h"
#include "../ps/proc_list.h"

extern int duneos_supervisor_signal_pid(int pid, int sig);

#define KILLALL_MAX_ARGS 16
#define KILLALL_MAX_PROCS 16

static void say(const char *line, int is_error, void *ctx)
{
    (void)ctx;
    int fd = is_error ? STDERR_FILENO : STDOUT_FILENO;
    write(fd, line, strlen(line));
    write(fd, "\n", 1);
}

static int list(kill_proc_t *out, int max)
{
    proc_entry_t procs[KILLALL_MAX_PROCS];
    int n = proc_list_read(procs, max < KILLALL_MAX_PROCS ? max : KILLALL_MAX_PROCS);
    for (int i = 0; i < n; i++) {
        out[i].pid = procs[i].pid;
        strncpy(out[i].name, procs[i].name, sizeof(out[i].name) - 1);
        out[i].name[sizeof(out[i].name) - 1] = '\0';
    }
    return n;
}

void app_main(void)
{
    char buf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[KILLALL_MAX_ARGS]; char *cwd;
    int argc = duneos_bin_args(buf, sizeof(buf), &cwd, argv, KILLALL_MAX_ARGS);

    int rc = killall_cli_run(argc, argv, list, duneos_supervisor_signal_pid, say, NULL);
    if (rc != KILL_EXIT_OK) duneos_exit(rc);
}
