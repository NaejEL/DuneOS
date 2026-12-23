#pragma once

/*
 * The syslog line and the log root, written once for the two writers (dlog and syslogd)
 * and for the reader (logread). The line formatter is pure (no I/O, no clock), so the host
 * suite runs the shipped code (tests/host/test_dlog_format.c).
 *
 * A line is the BSD syslog one:  "Mmm dd hh:mm:ss <host> <tag>[<pid>]: <msg>", the day
 * space-padded, the time UTC (DuneOS keeps no time zone). Before the clock is set the time
 * is the epoch, which is what the wall clock reads.
 *
 * Logs live on the card or nowhere: a line written to the internal flash costs about one
 * erase once a file passes 512 B, so without a card there is no log file at all and the
 * warnings and errors go to the kernel ring (/dev/kmsg).
 */

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define LOG_ROOT_SD  "/sd/var/log"
#define LOG_NAME_MAX 32
#define LOG_PATH_MAX 80   /* the longest path log_rotate() takes, with its ".N" */

/* Writes the head of a record, "Mmm dd hh:mm:ss <host> <who>: ", into out (NUL-terminated, cut
 * at cap - 1) and returns its length; the message follows it (snprintf into the rest). who is
 * "<tag>[<pid>]" or a bare tag (a kernel line has no pid); host is log_read_host()'s. */
int log_stamp(char *out, size_t cap, uint32_t unix_sec, const char *host, const char *who);

/* Up to cap - 1 bytes of the file at path into buf, NUL-terminated. Returns the byte count,
 * or -1 when the file cannot be opened (buf is then empty). */
ssize_t log_slurp(const char *path, char *buf, size_t cap);

/* The first word of /etc/hostname into host, "duneos" when there is none. */
void log_read_host(char *host, size_t cap);

/* Rotation: path becomes path.0, path.0 path.1 ... path.(keep-1), and the oldest is removed.
 * keep is 0 to 9; 0 removes the file. path is shorter than LOG_PATH_MAX - 2. 0 on success,
 * else -1. */
int log_rotate(const char *path, int keep);

/*
 * A fault that repeats (a connect that keeps failing, a scan, a clock sync) is logged a
 * bounded number of times until the next success, whatever the destination.
 */
#define LOG_REPEAT_LIMIT 3

/* The streak stops growing one past the limit, so a daemon that keeps it across respawns
 * rewrites its record only while lines are still being logged. */
typedef struct {
    uint32_t streak;
} log_repeat_t;

/* Call at each failure: 1 when this one is to be logged (the first LOG_REPEAT_LIMIT of a
 * streak), else 0. */
int log_repeat_failed(log_repeat_t *r);

/* Call at a success: ends the streak. Returns 1 when failures had been logged. */
int log_repeat_ok(log_repeat_t *r);
