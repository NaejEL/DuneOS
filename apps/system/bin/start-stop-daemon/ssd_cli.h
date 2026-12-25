#pragma once

#include <stddef.h>

/*
 * The part of `start-stop-daemon` that needs neither the kernel nor libdune, so the host
 * suite runs the shipped code (tests/host/test_start_stop_daemon.c). BusyBox's applet,
 * the one subset DuneOS keeps: `-S -b -x PATH [-- ARGS...]`, start PATH detached, with no
 * terminal.
 */

#define SSD_USAGE "usage: start-stop-daemon -S -b -x PATH [-- ARGS...]"

typedef struct {
    const char *exec;   /* the program, as typed after -x */
    char      **args;   /* what follows `--` */
    int         nargs;
} ssd_req_t;

/* 0 and the request, or -1 with the one-line refusal in `msg`: the usage, or the name of
 * the flag this subset does not carry (`-K`, `-p`, ... and `-S` with no `-b`). */
int ssd_parse(int argc, char **argv, ssd_req_t *r, char *msg, size_t n);

/* The name the supervisor knows the program by: the last component of `exec`, without a
 * `.dap` suffix. */
void ssd_name(const char *exec, char *out, size_t n);

/* The line printed for a program that already runs, then its pid on a line of its own
 * (BusyBox's wording). */
void ssd_running_msg(const char *exec, int pid, char *out, size_t n);
