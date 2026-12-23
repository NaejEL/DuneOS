#pragma once

/*
 * PROC-01: the part of `kill` that needs neither the kernel nor libdune, so the host
 * suite runs the shipped code (tests/host/test_kill_cli.c).
 */

#define KILL_EXIT_OK    0
#define KILL_EXIT_FAIL  1

typedef int  (*kill_stop_fn)(const char *name);
typedef void (*kill_say_fn)(const char *line, int is_error, void *ctx);

/* argv[0] is the command name. `say` gets one line without its terminator, and
 * is_error 1 for a diagnostic (stderr), 0 for the success line (stdout).
 * Returns the exit status: KILL_EXIT_OK when every name was stopped. */
int kill_cli_run(int argc, char **argv, kill_stop_fn stop, kill_say_fn say, void *ctx);

extern const char KILL_CLI_USAGE[];
