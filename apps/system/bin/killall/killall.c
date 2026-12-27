/*
 * killall — send a signal (TERM by default) to every running app of a name. A service
 * with a restart policy is relaunched as after any exit; `service NAME stop` ends it for good.
 */

#include <string.h>
#include <unistd.h>

#include <duneos/bin_args.h>

#include "../kill/kill_cli.h"
#include "../ps/proc_list.h"

extern int duneos_supervisor_signal_pid(int pid, int sig);

#define KILLALL_MAX_ARGS (KILLALL_MAX_NAMES + 2)

static void say(const char *line, int is_error, void *ctx)
{
    (void)ctx;
    int fd = is_error ? STDERR_FILENO : STDOUT_FILENO;
    write(fd, line, strlen(line));
    write(fd, "\n", 1);
}

typedef struct { kill_visit_fn visit; void *ctx; } relay_t;

static int relay(const proc_entry_t *e, void *arg)
{
    relay_t     *r = arg;
    kill_proc_t  p = { .pid = e->pid };
    strncpy(p.name, e->name, sizeof(p.name) - 1);
    return r->visit(&p, r->ctx);
}

static int each(kill_visit_fn visit, void *ctx)
{
    relay_t r = { visit, ctx };
    return proc_list_each(relay, &r);
}

void app_main(void)
{
    char buf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[KILLALL_MAX_ARGS]; char *cwd;
    int argc = duneos_bin_args(buf, sizeof(buf), &cwd, argv, KILLALL_MAX_ARGS);

    int rc = killall_cli_run(argc, argv, each, getpid(), duneos_supervisor_signal_pid, say, NULL);
    if (rc != KILL_EXIT_OK) duneos_exit(rc);
}
