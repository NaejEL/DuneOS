#pragma once

/*
 * The syslog line and the log root, written once for the two writers (dlog and syslogd)
 * and for the reader (logread). Pure: no I/O, no clock, so the host suite runs the shipped
 * code (tests/host/test_dlog_format.c).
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

#define LOG_ROOT_SD  "/sd/var/log"
#define LOG_NAME_MAX 32

/* The directory every log writer uses: LOG_ROOT_SD with a card, NULL without one. */
const char *log_root(int sd_mounted);

/* Formats one record into out (no trailing newline). Returns its length, truncated to
 * cap - 1 bytes. host and tag fall back to "duneos" and "-" when empty; a negative pid
 * leaves "[<pid>]" out, as a kernel line has none. */
int log_format_line(char *out, size_t cap, int64_t unix_sec, const char *host,
                    const char *tag, int pid, const char *msg);

/* The kernel-ring priority prefix ("<3>" error, "<4>" warning) of a dlog level: 0 for an
 * error, 1 for a warning; NULL for a level that is not worth a ring record. */
const char *log_ring_prefix(int level);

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
