#pragma once

/*
 * ntpd's pure half: the command line, /etc/ntp.conf and the server choice, so the host suite
 * runs the shipped code (tests/host/test_ntpd_conf.c).
 *
 * The flags are BusyBox ntpd's: -n (accepted: DuneOS daemons always run in the foreground),
 * -q (set the clock once and exit) and -p SERVER, which may repeat. ntp.conf is the subset
 * `server HOST [iburst]`; any other keyword is refused naming it and its line. -p replaces
 * the file's servers; with neither, the one default server is used.
 */

#include <stddef.h>

#define NTPD_EXIT_USAGE   1
#define NTPD_USAGE        "usage: ntpd [-n] [-q] [-p SERVER]..."

#define NTPD_MAX_SERVERS  4
#define NTPD_HOST_MAX     48
#define NTPD_DEFAULT_SERVER "pool.ntp.org"

typedef struct {
    char host[NTPD_MAX_SERVERS][NTPD_HOST_MAX];
    int  n;
} ntpd_servers_t;

typedef struct {
    ntpd_servers_t peers;     /* the -p operands */
    int            quit;      /* -q */
    int            bad;       /* the offending option letter on a usage error, '-' for a missing operand */
} ntpd_args_t;

/* argv[0] is "ntpd". 0, or -EINVAL with a->bad set. */
int ntpd_parse_args(int argc, char **argv, ntpd_args_t *a);

/* Parses the text of an ntp.conf into s (replacing its servers). 0, or -EINVAL with msg set
 * to "ntp.conf: line N: ..." naming the keyword. */
int ntpd_conf_parse(const char *text, ntpd_servers_t *s, char *msg, size_t msgcap);

/* The servers to ask: the -p ones when there are any, else the file's, else the default. */
void ntpd_servers_pick(const ntpd_servers_t *peers, const ntpd_servers_t *file, ntpd_servers_t *out);

/* One interface as the scheduler sees it. */
typedef struct {
    const char *name;
    int         has_default_route;
} ntpd_iface_t;

/* A sync may run whenever any interface, WiFi or Ethernet, has a default route. */
int ntpd_link_up(const ntpd_iface_t *ifs, int n);
