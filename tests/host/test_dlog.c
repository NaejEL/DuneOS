/*
 * sdk/log — which backend a line reaches (TEMBED-UI-02), from the SHIPPED
 * sdk/log/dlog.c (included here) with stat/mkdir/open/read/write/close replaced by
 * recording stand-ins.
 *
 * With a card dlog() appends to /sd/var/log/<app>.log; without one it never creates or
 * appends to a file (a log line on the flash costs an erase): warnings and errors go to
 * /dev/kmsg and the rest is dropped. dlog_sd() writes only on the card.
 */

#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "tassert.h"

static int  s_sd_mounted;
static int  s_opens, s_writes;
static char s_opened[96];
static int  s_flags;
static char s_last_line[300];

static int t_stat(const char *path, struct stat *st)
{
    if (strcmp(path, "/sd") != 0 || !s_sd_mounted) return -1;
    memset(st, 0, sizeof *st);
    st->st_mode = S_IFDIR;
    return 0;
}

static int t_mkdir(const char *path, mode_t mode) { (void)path; (void)mode; return 0; }

static int t_open(const char *path, int flags, ...)
{
    if (strcmp(path, "/etc/hostname") == 0) return 3;
    s_opens++;
    s_flags = flags;
    snprintf(s_opened, sizeof s_opened, "%s", path);
    return 4;
}

static ssize_t t_read(int fd, void *buf, size_t n)
{
    if (fd != 3) return -1;
    const char host[] = "bench\nignored\n";
    size_t k = sizeof host - 1 < n ? sizeof host - 1 : n;
    memcpy(buf, host, k);
    return (ssize_t)k;
}

static ssize_t t_write(int fd, const void *buf, size_t n)
{
    (void)fd;
    s_writes++;
    size_t k = n < sizeof s_last_line - 1 ? n : sizeof s_last_line - 1;
    memcpy(s_last_line, buf, k);
    s_last_line[k] = '\0';
    return (ssize_t)n;
}

static long s_file_size;
static int  s_unlinks, s_renames;
static char s_renamed_from[96], s_renamed_to[96];

static off_t t_lseek(int fd, off_t off, int whence)
{
    (void)fd; (void)off; (void)whence;
    return s_file_size;
}

static int t_unlink(const char *path) { (void)path; s_unlinks++; return 0; }

static int t_rename(const char *from, const char *to)
{
    s_renames++;
    snprintf(s_renamed_from, sizeof s_renamed_from, "%s", from);
    snprintf(s_renamed_to, sizeof s_renamed_to, "%s", to);
    return 0;
}

static int t_close(int fd) { (void)fd; return 0; }
static pid_t t_getpid(void) { return 7; }
static int t_clock_gettime(clockid_t id, struct timespec *ts)
{
    (void)id;
    ts->tv_sec = 1767225600;
    ts->tv_nsec = 0;
    return 0;
}

#define stat(p, s)         t_stat(p, s)
#define mkdir(p, m)        t_mkdir(p, m)
#define open(...)          t_open(__VA_ARGS__)
#define read(fd, b, n)     t_read(fd, b, n)
#define write(fd, b, n)    t_write(fd, b, n)
#define close(fd)          t_close(fd)
#define lseek(fd, o, w)    t_lseek(fd, o, w)
#define unlink(p)          t_unlink(p)
#define rename(a, b)       t_rename(a, b)
#define getpid()           t_getpid()
#define clock_gettime(i, t) t_clock_gettime(i, t)

#include "../../sdk/log/dlog.c"

#undef lseek
#undef unlink
#undef rename

#undef stat
#undef mkdir
#undef open
#undef read
#undef write
#undef close
#undef getpid
#undef clock_gettime

#include "duneos/dlog.h"

static void start(int sd)
{
    s_sd_mounted = sd;
    s_opens = s_writes = 0;
    s_opened[0] = s_last_line[0] = '\0';
    CHECK_INT(dlog_open("launcher"), 0);
}

static void test_without_a_card_the_sd_only_path_opens_nothing(void)
{
    start(0);
    dlog_sd(DLOG_INFO, "frame: n=%d", 8);
    DLOGI_SD("launching %s", "/bin/x.dap");
    DLOGD_SD("detail");
    DLOGW_SD("warning");
    CHECK_INT(s_opens, 0);
    CHECK_INT(s_writes, 0);
}

static void test_with_a_card_the_sd_only_path_appends_to_the_sd_log(void)
{
    start(1);
    dlog_sd(DLOG_INFO, "frame: n=%d", 8);
    CHECK_INT(s_opens, 1);
    CHECK_STR(s_opened, "/sd/var/log/launcher.log");
    CHECK_INT(s_writes, 1);
    CHECK_STR(s_last_line, "Jan  1 00:00:00 bench launcher[7]: frame: n=8\n");
}

static void test_without_a_card_a_warning_reaches_the_ring_and_no_file_is_made(void)
{
    start(0);
    dlog(DLOG_WARN, "wallpaper unusable (%d)", -5);
    CHECK_INT(s_opens, 1);
    CHECK_STR(s_opened, "/dev/kmsg");
    CHECK_INT(s_flags & O_ACCMODE, O_WRONLY);
    CHECK_INT(s_flags & (O_CREAT | O_APPEND), 0);
    CHECK_STR(s_last_line, "<4>wallpaper unusable (-5)");

    s_opens = s_writes = 0;
    DLOGE("no display");
    CHECK_STR(s_opened, "/dev/kmsg");
    CHECK_STR(s_last_line, "<3>no display");
}

static void test_without_a_card_info_and_debug_are_dropped(void)
{
    start(0);
    DLOGI("connected");
    DLOGD("detail");
    CHECK_INT(s_opens, 0);
    CHECK_INT(s_writes, 0);
}

static void test_with_a_card_every_level_is_a_syslog_line_in_the_app_file(void)
{
    start(1);
    DLOGE("no display");
    CHECK_STR(s_opened, "/sd/var/log/launcher.log");
    CHECK_STR(s_last_line, "Jan  1 00:00:00 bench launcher[7]: no display\n");
}

static void test_the_app_file_rotates_itself_past_its_cap(void)
{
    start(1);
    s_file_size = 100;
    s_renames = s_unlinks = 0;
    DLOGI("small");
    CHECK_INT(s_renames, 0);

    s_file_size = 64L * 1024;
    DLOGI("big");
    CHECK_INT(s_renames, 1);
    CHECK_STR(s_renamed_from, "/sd/var/log/launcher.log");
    CHECK_STR(s_renamed_to, "/sd/var/log/launcher.log.0");
    CHECK_INT(s_opens, 3);
    s_file_size = 0;
}

static void test_the_ring_never_gets_an_info_line_with_a_card(void)
{
    start(1);
    DLOGI("connected");
    CHECK(strcmp(s_opened, "/dev/kmsg") != 0);
}

static void test_a_long_ring_record_is_cut_and_keeps_its_priority(void)
{
    start(0);
    char big[400];
    memset(big, 'x', sizeof big - 1);
    big[sizeof big - 1] = '\0';
    DLOGE("%s", big);
    CHECK_STR(s_opened, "/dev/kmsg");
    CHECK(strncmp(s_last_line, "<3>xxx", 6) == 0);
    CHECK(strlen(s_last_line) <= 3 + 143);
    DLOGD("%s", big);
    DLOGI("%s", big);
    CHECK_INT(s_writes, 1);
}

static void test_the_level_gate_without_a_card(void)
{
    start(0);
    DLOGW("w");
    CHECK_STR(s_last_line, "<4>w");
    DLOGE("e");
    CHECK_STR(s_last_line, "<3>e");
    CHECK_INT(s_writes, 2);
    DLOGI("i");
    DLOGD("d");
    CHECK_INT(s_writes, 2);
}

static void test_nothing_is_written_before_dlog_open_or_after_dlog_close(void)
{
    s_sd_mounted = 1;
    s_opens = 0;
    dlog_close();
    dlog(DLOG_INFO, "x");
    dlog_sd(DLOG_INFO, "x");
    CHECK_INT(s_opens, 0);
    CHECK_INT(dlog_open(""), -1);
}

int main(void)
{
    test_without_a_card_the_sd_only_path_opens_nothing();
    test_with_a_card_the_sd_only_path_appends_to_the_sd_log();
    test_without_a_card_a_warning_reaches_the_ring_and_no_file_is_made();
    test_without_a_card_info_and_debug_are_dropped();
    test_with_a_card_every_level_is_a_syslog_line_in_the_app_file();
    test_the_app_file_rotates_itself_past_its_cap();
    test_the_ring_never_gets_an_info_line_with_a_card();
    test_a_long_ring_record_is_cut_and_keeps_its_priority();
    test_the_level_gate_without_a_card();
    test_nothing_is_written_before_dlog_open_or_after_dlog_close();
    return t_report("test_dlog");
}
