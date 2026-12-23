#pragma once

/*
 * ping's flags and the text of its output, in BusyBox's wording, so the host suite runs the
 * shipped code (tests/host/test_ping_fmt.c). No libc beyond snprintf and no kernel call.
 *
 * A lost request prints nothing, as BusyBox does: the gap in `seq=` is the loss.
 */

#include <stddef.h>
#include <stdint.h>

#define PING_EXIT_OK     0
#define PING_EXIT_FAIL   1
#define PING_EXIT_USAGE  1

#define PING_USAGE "usage: ping [-c COUNT] [-W SECONDS] [-q] [-v] HOST"

#define PING_DATA_LEN        56
#define PING_COUNT_MAX       100000
#define PING_WAIT_DEFAULT_S  1
#define PING_WAIT_MAX_S      60

typedef struct {
    int         count;      /* 0: until stopped */
    int         wait_s;
    int         quiet;
    int         verbose;
    const char *host;
} ping_args_t;

/* argv[0] is "ping". Returns 0, or the offending flag character; `*bad_arg` is then the text
 * to quote for a bad number, NULL for an unknown flag. An operand count other than one gives
 * '-' with `*bad_arg` the extra operand (NULL when the host is missing). */
int ping_parse(int argc, char **argv, ping_args_t *a, const char **bad_arg);

void ping_fmt_header(const char *host, const char *ip, char *out, size_t cap);
void ping_fmt_reply(int bytes, const char *ip, int seq, int ttl, int64_t rtt_us,
                    char *out, size_t cap);

typedef struct {
    int     sent, received;
    int64_t min_us, max_us, sum_us;
} ping_stats_t;

void ping_stats_add(ping_stats_t *s, int64_t rtt_us);

/* Up to two lines after the `--- host ping statistics ---` one; returns how many were
 * written to `lines`. */
int ping_fmt_stats(const ping_stats_t *s, char lines[2][128]);
