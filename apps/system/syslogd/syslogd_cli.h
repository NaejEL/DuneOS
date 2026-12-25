#pragma once

/*
 * syslogd's pure half: the command line, /etc/syslog.conf and the kernel record parser, so
 * the host suite runs the shipped code (tests/host/test_syslogd_conf.c).
 *
 * The flags are BusyBox syslogd's: -O FILE, -s SIZE (KiB before a file rotates), -b N
 * (rotated files kept) and -n (accepted: DuneOS daemons always run in the foreground).
 * Anything else is a usage error. The configuration is syslog.conf's `selector file`
 * lines: the facility `*`, kern, user or daemon, the priority `*`, err, warning, info or
 * debug, and a file directly under /var/log. Any other line is refused with its number.
 * A value is never echoed back.
 */

#include <stddef.h>
#include <stdint.h>

#define SYSLOGD_EXIT_USAGE 1

#define SYSLOGD_USAGE "usage: syslogd [-n] [-O FILE] [-s SIZE] [-b N]"

#define SYSLOGD_DEFAULT_FILE "/var/log/messages"
#define SYSLOGD_DEFAULT_SIZE_KB 128
#define SYSLOGD_DEFAULT_KEEP    3
#define SYSLOGD_MAX_KEEP        9
#define SYSLOGD_MAX_SIZE_KB     4096
#define SYSLOGD_MAX_RULES       8
#define SYSLOGD_FILE_MAX        40   /* the longest "/var/log/<name>" */
#define SYSLOGD_PATH_MAX        48   /* the same on the card, "/sd/var/log/<name>" */
#define SYSLOGD_LOG_DIR         "/var/log/"

typedef struct {
    const char *file;   /* SYSLOGD_DEFAULT_FILE, or the -O argument itself */
    long size_kb;
    int  keep;
    int  bad;     /* the offending option letter on a usage error, '-' for a missing argument */
} syslogd_args_t;

/* 0 when name is a file directly under /var/log (no sub-directory, no dot file). */
int syslogd_file_ok(const char *name);

/* argv[0] is "syslogd". 0, or -EINVAL with a->bad set. */
int syslogd_parse_args(int argc, char **argv, syslogd_args_t *a);

#define SYSLOGD_FAC_ANY    (-1)
#define SYSLOGD_FAC_KERN   0
#define SYSLOGD_FAC_USER   1
#define SYSLOGD_FAC_DAEMON 3

typedef struct {
    int8_t facility;               /* SYSLOGD_FAC_* */
    int8_t max_level;              /* 7 for `.*`; a record matches when its level <= this */
    char   file[SYSLOGD_PATH_MAX]; /* "/var/log/<name>" as written, held as its path on the card */
} syslogd_rule_t;

typedef struct {
    syslogd_rule_t rule[SYSLOGD_MAX_RULES];
    int            n;
} syslogd_conf_t;

/* Parses the text of a syslog.conf into c (replacing its rules); the text is cut up in place.
 * 0, or -EINVAL with msg set to "syslog.conf: line N: ..." (never the line's text). */
int syslogd_conf_parse(char *text, syslogd_conf_t *c, char *msg, size_t msgcap);

/* The one rule every start has without a syslog.conf: `*.*` to the -O file (a "/var/log/" name). */
void syslogd_conf_default(syslogd_conf_t *c, const char *file);

/* Whether rule r takes a record of facility/level. */
static inline int syslogd_rule_matches(const syslogd_rule_t *r, int facility, int level)
{
    return (r->facility == SYSLOGD_FAC_ANY || r->facility == facility) && level <= r->max_level;
}

/* Whether a file of `bytes` has reached the cap. */
static inline int syslogd_needs_rotation(long bytes, long size_kb)
{
    return bytes >= size_kb * 1024L;
}

/*
 * One /dev/kmsg record, "pri,seq,ts_us,-;text\n" with optional " TAG=name\n" lines. rec is
 * NUL-terminated at len and is cut up in place: text and tag point into it. Returns 0 and
 * fills the fields, or -EINVAL for a record that is not one. tag is "kernel" when the record
 * names none. The record's own time is not kept: syslogd stamps a line when it drains it.
 */
typedef struct {
    int         facility;
    int         level;
    const char *tag;
    const char *text;
} syslogd_rec_t;

int syslogd_parse_kmsg(char *rec, size_t len, syslogd_rec_t *out);
