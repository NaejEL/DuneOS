#pragma once

#include <stdint.h>

/*
 * telnetd's command line, BusyBox's: [-p PORT] [-b ADDR] [-l /bin/login] [-F]. Pure, so the host
 * suite runs the shipped code (tests/host/test_telnetd_args.c).
 *
 * -p defaults to 23. -b listens on one IPv4 address only (default: every interface). -l accepts
 * only /bin/login, the default: a shell with no login is the thing this service stopped
 * offering, so /bin/sh and every other program are refused by name. -F is accepted, foreground
 * being the only mode.
 */

#define TELNETD_DEFAULT_PORT 23
#define TELNETD_LOGIN_PROG   "/bin/login"
#define TELNETD_EXIT_USAGE   1

#define TELNETD_USAGE "usage: telnetd [-p PORT] [-b ADDR] [-l /bin/login] [-F]"

typedef struct {
    int      port;
    int      has_addr;
    uint8_t  addr[4];   /* -b, in network order */
    int      bad;       /* the offending option letter on an error, '-' for a missing or bad operand */
} telnetd_args_t;

/* argv[0] is "telnetd". 0, or -EINVAL with a->bad set. */
int telnetd_parse_args(int argc, char **argv, telnetd_args_t *a);

/* "a.b.c.d", each part 0..255, nothing else. 0 or -EINVAL. */
int telnetd_parse_addr(const char *s, uint8_t out[4]);
