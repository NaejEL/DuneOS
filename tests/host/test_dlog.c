/*
 * sdk/log — which backend a line reaches (TEMBED-UI-02), from the SHIPPED
 * sdk/log/dlog.c (included here) with stat/mkdir/open/write/close replaced by
 * recording stand-ins.
 *
 * dlog() keeps its fallback to /log/<app>.log; dlog_sd() writes only when the
 * backend is the SD card and never opens a file otherwise.
 */

#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <unistd.h>

#include "tassert.h"

static int  s_sd_mounted;
static int  s_opens, s_writes;
static char s_opened[96];
static char s_last_line[256];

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
    (void)flags;
    s_opens++;
    snprintf(s_opened, sizeof s_opened, "%s", path);
    return 4;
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

static int t_close(int fd) { (void)fd; return 0; }

static time_t s_now;
static int t_clock_gettime(clockid_t id, struct timespec *ts)
{
    (void)id;
    ts->tv_sec = s_now;
    ts->tv_nsec = 0;
    return 0;
}

#define clock_gettime(id, ts) t_clock_gettime(id, ts)
#define stat(p, s)       t_stat(p, s)
#define mkdir(p, m)      t_mkdir(p, m)
#define open(...)        t_open(__VA_ARGS__)
#define write(fd, b, n)  t_write(fd, b, n)
#define close(fd)        t_close(fd)

#include "../../sdk/log/dlog.c"

#undef clock_gettime
#undef stat
#undef mkdir
#undef open
#undef write
#undef close

#include "duneos/dlog.h"

static void start(int sd)
{
    s_now = 100;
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
    CHECK_STR(s_opened, "/sd/log/launcher.log");
    CHECK_INT(s_writes, 1);
    CHECK(strstr(s_last_line, "I launcher: frame: n=8\n") != NULL);
}

static void test_plain_dlog_still_falls_back_to_the_flash_log(void)
{
    start(0);
    dlog(DLOG_WARN, "wallpaper unusable (%d)", -5);
    CHECK_INT(s_opens, 1);
    CHECK_STR(s_opened, "/log/launcher.log");
    CHECK(strstr(s_last_line, "W launcher: wallpaper unusable (-5)\n") != NULL);

    start(1);
    DLOGE("no display");
    CHECK_STR(s_opened, "/sd/log/launcher.log");
    CHECK(strstr(s_last_line, "E launcher: no display\n") != NULL);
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

static void test_flash_fallback_writes_one_line_per_gap_and_counts_the_rest(void)
{
    start(0);
    dlog(DLOG_INFO, "first");
    CHECK_INT(s_writes, 1);
    CHECK(strstr(s_last_line, "first\n") != NULL);
    CHECK(strstr(s_last_line, "held back") == NULL);

    s_now = 100 + DLOG_FLASH_MIN_GAP_S - 1;
    dlog(DLOG_INFO, "b");
    dlog(DLOG_WARN, "c");
    CHECK_INT(s_writes, 1);

    s_now = 100 + DLOG_FLASH_MIN_GAP_S;
    dlog(DLOG_INFO, "after the gap");
    CHECK_INT(s_writes, 2);
    CHECK(strstr(s_last_line, "I launcher: (+2 held back) after the gap\n") != NULL);

    s_now += DLOG_FLASH_MIN_GAP_S;
    dlog(DLOG_INFO, "again");
    CHECK_INT(s_writes, 3);
    CHECK(strstr(s_last_line, "held back") == NULL);
}

static void test_the_sd_backend_is_never_rate_limited(void)
{
    start(1);
    for (int i = 0; i < 5; i++) dlog(DLOG_INFO, "line %d", i);
    CHECK_INT(s_writes, 5);
    CHECK(strstr(s_last_line, "held back") == NULL);
}

static void test_close_flushes_the_held_back_count_once(void)
{
    start(0);
    dlog(DLOG_INFO, "first");
    dlog(DLOG_INFO, "held");
    CHECK_INT(s_writes, 1);
    dlog_close();
    CHECK_INT(s_writes, 2);
    CHECK(strstr(s_last_line, "(+1 held back) closed\n") != NULL);

    start(0);
    dlog(DLOG_INFO, "only");
    dlog_close();
    CHECK_INT(s_writes, 1);
}

int main(void)
{
    test_flash_fallback_writes_one_line_per_gap_and_counts_the_rest();
    test_the_sd_backend_is_never_rate_limited();
    test_close_flushes_the_held_back_count_once();
    test_without_a_card_the_sd_only_path_opens_nothing();
    test_with_a_card_the_sd_only_path_appends_to_the_sd_log();
    test_plain_dlog_still_falls_back_to_the_flash_log();
    test_nothing_is_written_before_dlog_open_or_after_dlog_close();
    return t_report("test_dlog");
}
