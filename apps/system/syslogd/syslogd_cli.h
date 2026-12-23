#pragma once

/*
 * syslogd's pure half: the command line, /etc/syslog.conf, the rotation and the kernel
 * record parser, so the host suite runs the shipped code (tests/host/test_syslogd_conf.c).
 *
 * The flags are BusyBox syslogd's: -O FILE, -s SIZE (KiB before a file rotates), -b N
 * (rotated files kept) and -n (accepted: DuneOS daemons always run in the foreground).
 * Anything else is a usage error. The configuration is syslog.conf's `selector file`
 * lines: the facility `*`, kern, user or daemon, the priority `*`, err, warning, info or
 * debug; any other syntax is refused naming the line. A value is never echoed back.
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
#define SYSLOGD_FILE_MAX        48
#define SYSLOGD_DIR_CAP         (4L * 1024 * 1024)

typedef struct {
    char file[SYSLOGD_FILE_MAX];
    long size_kb;
    int  keep;
    int  bad;     /* the offending option letter on a usage error, '-' for a missing argument */
} syslogd_args_t;

/* argv[0] is "syslogd". 0, or -EINVAL with a->bad set. */
int syslogd_parse_args(int argc, char **argv, syslogd_args_t *a);

#define SYSLOGD_FAC_ANY    (-1)
#define SYSLOGD_FAC_KERN   0
#define SYSLOGD_FAC_USER   1
#define SYSLOGD_FAC_DAEMON 3

typedef struct {
    int  facility;                 /* SYSLOGD_FAC_* */
    int  max_level;                /* 7 for `.*`; a record matches when its level <= this */
    char file[SYSLOGD_FILE_MAX];   /* the name as written, under /var/log */
} syslogd_rule_t;

typedef struct {
    syslogd_rule_t rule[SYSLOGD_MAX_RULES];
    int            n;
} syslogd_conf_t;

/* Parses the text of a syslog.conf into c (replacing its rules). 0, or -EINVAL with msg
 * set to "syslog.conf: line N: ..." (never the line's value, only the selector or key). */
int syslogd_conf_parse(const char *text, syslogd_conf_t *c, char *msg, size_t msgcap);

/* The rule every start has without a syslog.conf: `*.*` to the -O file. */
void syslogd_conf_default(syslogd_conf_t *c, const char *file);

/* Whether rule r takes a record of facility/level. */
int syslogd_rule_matches(const syslogd_rule_t *r, int facility, int level);

/* The path of a configured name ("/var/log/kern") under the log root, or -EINVAL when it is
 * not a name directly under /var/log. */
int syslogd_resolve(const char *root, const char *name, char *out, size_t cap);

/*
 * One /dev/kmsg record, "pri,seq,ts_us,-;text\n" with optional " TAG=name\n" lines. Returns
 * 0 and fills the fields, or -EINVAL for a record that is not one. tag is "kernel" when the
 * record names none.
 */
typedef struct {
    int      facility;
    int      level;
    uint64_t ts_us;
    char     tag[24];
    char     text[160];
} syslogd_rec_t;

int syslogd_parse_kmsg(const char *rec, size_t len, syslogd_rec_t *out);

/* Rotation. The names are base, base.0 ... base.(keep-1); the oldest is removed. */
typedef struct {
    int (*unlink_fn)(const char *path, void *ctx);
    int (*rename_fn)(const char *from, const char *to, void *ctx);
    void *ctx;
} syslogd_fsops_t;

/* Whether a file of `bytes` has reached the cap. */
int syslogd_needs_rotation(long bytes, long size_kb);

/* 0 on success. keep 0 removes the file instead of renaming it. */
int syslogd_rotate(const char *path, int keep, const syslogd_fsops_t *ops);

/* A directory entry written by a rotation: ends in ".<digits>". */
int syslogd_is_rotated(const char *name);
