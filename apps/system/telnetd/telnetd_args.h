#pragma once

/*
 * telnetd's command line, BusyBox's: [-p PORT] [-l PROG] [-F]. Pure, so the host suite
 * runs the shipped code (tests/host/test_telnetd_args.c).
 *
 * -p defaults to 23. -l accepts only /bin/sh, which here is the built-in shell: another
 * program cannot own a socket as its console. -F is accepted, foreground being the only mode.
 */

#define TELNETD_DEFAULT_PORT 23
#define TELNETD_LOGIN_SHELL  "/bin/sh"
#define TELNETD_EXIT_USAGE   1

#define TELNETD_USAGE "usage: telnetd [-p PORT] [-l /bin/sh] [-F]"

typedef struct {
    int  port;
    int  bad;     /* the offending option letter on an error, '-' for a missing or bad operand */
} telnetd_args_t;

/* argv[0] is "telnetd". 0, or -EINVAL with a->bad set. */
int telnetd_parse_args(int argc, char **argv, telnetd_args_t *a);
