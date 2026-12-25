/*
 * sdk/log/dlog_ring.c — what a resident daemon sends to the kernel ring: the SHIPPED file
 * (included here) with open/write/close replaced by recording stand-ins. Only warnings and
 * errors are written, to /dev/kmsg, behind a "<3>" or "<4>" priority; info and debug are
 * dropped, a long record is cut, and nothing is ever a file.
 */

#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "tassert.h"

static int    s_opens, s_writes;
static char   s_opened[64];
static int    s_flags;
static char   s_last[300];
static size_t s_last_len;

static int t_open(const char *path, int flags, ...)
{
    s_opens++;
    s_flags = flags;
    snprintf(s_opened, sizeof s_opened, "%s", path);
    return 4;
}

static ssize_t t_write(int fd, const void *buf, size_t n)
{
    (void)fd;
    s_writes++;
    s_last_len = n < sizeof s_last - 1 ? n : sizeof s_last - 1;
    memcpy(s_last, buf, s_last_len);
    s_last[s_last_len] = '\0';
    return (ssize_t)n;
}

static int t_close(int fd) { (void)fd; return 0; }

#define open(...)       t_open(__VA_ARGS__)
#define write(fd, b, n) t_write(fd, b, n)
#define close(fd)       t_close(fd)

#include "../../sdk/log/dlog_ring.c"

#undef open
#undef write
#undef close

#include "duneos/dlog.h"

static void reset(void)
{
    s_opens = s_writes = 0;
    s_opened[0] = s_last[0] = '\0';
}

static void test_a_warning_and_an_error_reach_the_ring_with_their_priority(void)
{
    reset();
    CHECK_INT(dlog_open("wpa_supplicant"), 0);
    DLOGW("link lost (%d)", -5);
    CHECK_STR(s_opened, "/dev/kmsg");
    CHECK_INT(s_flags & O_ACCMODE, O_WRONLY);
    CHECK_INT(s_flags & (O_CREAT | O_APPEND | O_TRUNC), 0);
    CHECK_STR(s_last, "<4>link lost (-5)");

    DLOGE("no radio");
    CHECK_STR(s_last, "<3>no radio");
    CHECK_INT(s_writes, 2);
}

static void test_info_and_debug_are_never_written(void)
{
    reset();
    dlog_open("ntpd");
    DLOGI("synced");
    DLOGD("offset %d", 3);
    dlog(DLOG_INFO, "x");
    dlog((dlog_level_t)-1, "x");
    dlog((dlog_level_t)9, "x");
    CHECK_INT(s_opens, 0);
    CHECK_INT(s_writes, 0);
}

static void test_a_long_record_is_cut_and_keeps_its_priority(void)
{
    reset();
    char big[400];
    memset(big, 'x', sizeof big - 1);
    big[sizeof big - 1] = '\0';
    DLOGE("%s", big);
    CHECK_INT(s_writes, 1);
    CHECK(strncmp(s_last, "<3>xxx", 6) == 0);
    CHECK(s_last_len < 160);
    DLOGW("%s", big);
    CHECK(strncmp(s_last, "<4>xxx", 6) == 0);
}

static void test_the_name_is_checked_and_close_is_harmless(void)
{
    CHECK_INT(dlog_open(""), -1);
    CHECK_INT(dlog_open(NULL), -1);
    dlog_close();
    reset();
    DLOGW("still the ring");
    CHECK_INT(s_writes, 1);
}

int main(void)
{
    test_a_warning_and_an_error_reach_the_ring_with_their_priority();
    test_info_and_debug_are_never_written();
    test_a_long_record_is_cut_and_keeps_its_priority();
    test_the_name_is_checked_and_close_is_harmless();
    return t_report("test_dlog_ring");
}
