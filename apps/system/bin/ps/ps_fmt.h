#pragma once

/*
 * ps's pure half: its arguments and BusyBox's "PID USER TIME COMMAND" table over a list of
 * processes, so the host suite runs the shipped code (tests/host/test_ps_fmt.c).
 *
 * Named placeholders, kept until the kernel has them: USER is always root, TIME is always
 * 0:00 (no run-time accounting), PPID is always 1 (the boot context; the slot list carries
 * no parent). args is the app name: the kernel does not keep an app's command line.
 */

#include <stddef.h>

#define PS_EXIT_OK     0
#define PS_EXIT_USAGE  1

#define PS_USAGE "usage: ps [-o pid,ppid,user,time,comm,args]"

typedef struct {
    int         pid;
    const char *name;
} ps_proc_t;

/* One line per call, without its terminator; is_error 1 for a diagnostic (stderr). */
typedef void (*ps_say_fn)(const char *line, int is_error, void *ctx);

/* argv[0] is "ps". Prints the header and one row per process. Returns PS_EXIT_OK, or
 * PS_EXIT_USAGE for an unknown flag, an operand or an unknown -o column (BusyBox's own
 * `ps aux` is not accepted). */
int ps_run(int argc, char **argv, const ps_proc_t *procs, int n, ps_say_fn say, void *ctx);
