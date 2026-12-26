/* syslogd's copy of the previous boot's log, from the shipped syslogd.c over a fake /sys file
 * read in pieces and a card file kept in memory. */
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "tassert.h"

static int     t_open(const char *path, int flags, ...);
static ssize_t t_read(int fd, void *buf, size_t n);
static ssize_t t_write(int fd, const void *buf, size_t n);
static off_t   t_lseek(int fd, off_t o, int w);
static int     t_close(int fd);
static int     t_clock(clockid_t c, struct timespec *t);

#define open          t_open
#define read          t_read
#define write         t_write
#define lseek         t_lseek
#define close         t_close
#define clock_gettime t_clock
#include "../../apps/system/syslogd/syslogd.c"
#undef open
#undef read
#undef write
#undef lseek
#undef close
#undef clock_gettime

static const char *s_prev;
static size_t      s_at, s_step;
static char        s_log[16384];
static size_t      s_len;

void duneos_exit(int code) { exit(code); }
int  log_rotate(const char *file, int keep) { (void)file; (void)keep; return 0; }

static int t_clock(clockid_t c, struct timespec *t) { (void)c; t->tv_sec = 0; t->tv_nsec = 0; return 0; }
static off_t t_lseek(int fd, off_t o, int w) { (void)fd; (void)o; (void)w; return (off_t)s_len; }
static int t_close(int fd) { (void)fd; return 0; }
static int t_open(const char *path, int flags, ...)
{
    (void)flags;
    if (strcmp(path, "/sys/fs/pstore/console-ramoops-0") == 0) return s_prev ? 50 : -1;
    CHECK_STR(path, "/sd/var/log/messages");
    return 51;
}
static ssize_t t_read(int fd, void *buf, size_t n)
{
    CHECK_INT(fd, 50);
    size_t left = strlen(s_prev) - s_at;
    if (n > left) n = left;
    if (n > s_step) n = s_step;
    memcpy(buf, s_prev + s_at, n);
    s_at += n;
    return (ssize_t)n;
}
static ssize_t t_write(int fd, const void *buf, size_t n)
{
    CHECK_INT(fd, 51);
    CHECK(s_len + n < sizeof(s_log));
    memcpy(s_log + s_len, buf, n);
    s_len += n;
    s_log[s_len] = '\0';
    return (ssize_t)n;
}

static const char *copy(const char *prev, size_t step)
{
    s_prev = prev;
    s_step = step;
    s_at = s_len = 0;
    s_log[0] = '\0';
    copy_previous_boot();
    return s_log;
}

#define P "Jan  1 00:00:00 board kernel: "
#define HEAD P "--- the previous boot's last messages ---\n"
#define TAIL P "--- this boot ---\n"

int main(void)
{
    snprintf(s_host, sizeof s_host, "board");
    syslogd_conf_default(&s_conf, SYSLOGD_DEFAULT_FILE);
    s_args.size_kb = 128;

    CHECK_STR(copy(NULL, 1), "");
    static const char two[] = "[    1.000000] a: one\n[    2.000000] Guru Meditation\n";
    static const char want[] = HEAD P "[    1.000000] a: one\n" P "[    2.000000] Guru Meditation\n" TAIL;
    for (size_t step = 1; step < 800; step += 7) CHECK_STR(copy(two, step), want);
    CHECK_STR(copy("no end of line", 5), HEAD TAIL);   /* the kernel always ends its lines */

    static char big[4001];
    for (int i = 0; i < 4000; i++) big[i] = i % 100 == 99 ? '\n' : 'x';
    copy(big, 4000);
    int lines = 0;
    for (const char *c = s_log; *c; c++) lines += *c == '\n';
    CHECK_INT(lines, 42);
    CHECK_INT(s_len, strlen(HEAD) + strlen(TAIL) + 40 * (strlen(P) + 100));

    memset(big, 'y', 4000);                            /* one endless line is cut, never a hang */
    copy(big, 4000);
    CHECK(strstr(s_log, TAIL) != NULL);
    return t_report("test_syslogd_prev");
}
