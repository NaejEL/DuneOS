#pragma once

/*
 * The part of `kill` and `killall` that needs neither the kernel nor libdune, so the host
 * suites run the shipped code (tests/host/test_kill_cli.c, test_killall_cli.c).
 */

#define KILL_EXIT_OK    0
#define KILL_EXIT_FAIL  1

#define KILL_SIGINT   2
#define KILL_SIGKILL  9
#define KILL_SIGTERM  15

/* One signal to one pid: 0, or -errno as duneos_supervisor_signal_pid answers. */
typedef int  (*kill_signal_fn)(int pid, int sig);
typedef void (*kill_say_fn)(const char *line, int is_error, void *ctx);

/* A running app: its pid and the name `ps` shows. */
typedef struct {
    int  pid;
    char name[64];
} kill_proc_t;

/* Called once per running app, in ascending pid order; a non-zero return ends the walk. */
typedef int (*kill_visit_fn)(const kill_proc_t *proc, void *ctx);

/* Walks the running apps, calling `visit` for each as it goes (no table); -1 when they
 * cannot be listed. */
typedef int (*kill_each_fn)(kill_visit_fn visit, void *ctx);

/* The most names one killall takes; more is refused on stderr with status 1. */
#define KILLALL_MAX_NAMES 32

/* argv[0] is the command name. `say` gets one line without its terminator, and
 * is_error 1 for a diagnostic (stderr), 0 for output (stdout).
 * Returns the exit status: KILL_EXIT_OK when every pid was signalled. */
int kill_cli_run(int argc, char **argv, kill_signal_fn sig, kill_say_fn say, void *ctx);

/* `killall [-SIG] NAME...`: every app named NAME gets the signal (TERM by default), once
 * each however many names match it. Apps born after `pid_ceiling` (when it is not
 * 0) are left alone: a service the signal makes restart is born with a higher pid and must
 * not be signalled again by the same walk. KILL_EXIT_FAIL when a name matched nothing, a
 * signal failed, the apps could not be listed or too many names were given. */
int killall_cli_run(int argc, char **argv, kill_each_fn each, int pid_ceiling,
                    kill_signal_fn sig, kill_say_fn say, void *ctx);

/* Whether `pid` was handed out after `ceiling`, judged on the kernel's pid ring (2..INT_MAX,
 * wrapping to 2), so a killall started just after a wrap still spares its newer pids and
 * signals every older one. */
int killall_pid_is_newer(int pid, int ceiling);

/* The name of a supported signal number, or NULL. */
const char *kill_signal_name(int sig);

extern const char KILL_CLI_USAGE[];
extern const char KILLALL_CLI_USAGE[];
