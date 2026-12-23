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

/* Fills at most `max` entries; returns how many. */
typedef int (*kill_list_fn)(kill_proc_t *out, int max);

/* argv[0] is the command name. `say` gets one line without its terminator, and
 * is_error 1 for a diagnostic (stderr), 0 for output (stdout).
 * Returns the exit status: KILL_EXIT_OK when every pid was signalled. */
int kill_cli_run(int argc, char **argv, kill_signal_fn sig, kill_say_fn say, void *ctx);

/* `killall [-SIG] NAME...`: every app named NAME gets the signal (TERM by default).
 * KILL_EXIT_FAIL when a name matched nothing or a signal failed. */
int killall_cli_run(int argc, char **argv, kill_list_fn list, kill_signal_fn sig,
                    kill_say_fn say, void *ctx);

/* The name of a supported signal number, or NULL. */
const char *kill_signal_name(int sig);

extern const char KILL_CLI_USAGE[];
extern const char KILLALL_CLI_USAGE[];
