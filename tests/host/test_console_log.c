/*
 * The kernel's log line must reach the console whatever fd 1 names. ESP-IDF 6.1 opens
 * stdin, stdout and stderr as fds 0, 1 and 2 on /dev/console (6.0 gave stdout fd 2), and
 * the first captured run puts /dev/shellpipe on fd 1. Shipped and compiled here:
 * platform/esp_idf/duneos_entry/console_log.c. Modelled: the native fd table, the
 * esp_vfs handles behind it, and the bind of captured_stdout.c.
 */

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "console_log.h"
#include "tassert.h"

#define NFDS 16

enum sink { S_NONE, S_CONSOLE, S_SHELLPIPE };

static int    s_fd_handle[NFDS];
static enum sink s_fd_sink[NFDS];
static int    s_next_handle;
static char   s_console[1024];
static char   s_shellpipe[1024];
static int    s_open_fails;

static void append(char *dst, const void *src, size_t n)
{
    size_t at = strlen(dst);
    memcpy(dst + at, src, n);
    dst[at + n] = '\0';
}

static int model_open(const char *path, int flags)
{
    (void)flags;
    if (s_open_fails) return -EIO;
    if (strcmp(path, "/dev/console")) return -ENOENT;
    return s_next_handle++;
}

static ssize_t model_write(int handle, const void *buf, size_t n)
{
    (void)handle;
    append(s_console, buf, n);
    return (ssize_t)n;
}

static ssize_t native_write(int fd, const void *buf, size_t n)
{
    append(s_fd_sink[fd] == S_SHELLPIPE ? s_shellpipe : s_console, buf, n);
    return (ssize_t)n;
}

static const console_log_ops_t s_ops = { .open = model_open, .write = model_write };

static void boot_6_1_1(void)
{
    memset(s_console, 0, sizeof(s_console));
    memset(s_shellpipe, 0, sizeof(s_shellpipe));
    s_next_handle = 0;
    s_open_fails = 0;
    for (int i = 0; i < 3; i++) {
        s_fd_handle[i] = s_next_handle++;
        s_fd_sink[i] = S_CONSOLE;
    }
}

static void first_bind(void)
{
    s_fd_sink[1] = S_SHELLPIPE;
}

static void log_line(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    console_log_vprintf(fmt, ap);
    va_end(ap);
}

static void test_stdout_lands_in_the_command_output_after_the_bind(void)
{
    boot_6_1_1();
    first_bind();
    native_write(1, "E (12) tag: boom\n", 17);
    CHECK_STR(s_shellpipe, "E (12) tag: boom\n");
    CHECK_STR(s_console, "");
}

static void test_log_reaches_the_console_after_the_bind(void)
{
    boot_6_1_1();
    CHECK_INT(console_log_open(&s_ops), 0);
    CHECK(console_log_active());
    CHECK(s_next_handle == 4);
    first_bind();
    log_line("E (%d) %s: another task\n", 40, "net");
    log_line("E (%d) %s: the child's own task\n", 41, "app");
    CHECK_STR(s_console, "E (40) net: another task\nE (41) app: the child's own task\n");
    CHECK_STR(s_shellpipe, "");
}

static void test_log_handle_is_in_no_native_fd(void)
{
    boot_6_1_1();
    CHECK_INT(console_log_open(&s_ops), 0);
    for (int fd = 0; fd < 3; fd++) CHECK(s_fd_handle[fd] != 3);
}

static void test_long_line_is_cut_and_ends_with_a_newline(void)
{
    boot_6_1_1();
    CHECK_INT(console_log_open(&s_ops), 0);
    char big[400];
    memset(big, 'x', sizeof(big) - 1);
    big[sizeof(big) - 1] = '\0';
    log_line("%s\n", big);
    size_t len = strlen(s_console);
    CHECK(len == 255);
    CHECK(s_console[len - 1] == '\n');
}

static void test_a_full_klog_line_is_written_whole(void)
{
    boot_6_1_1();
    CHECK_INT(console_log_open(&s_ops), 0);
    char text[255];
    memset(text, 'x', sizeof(text) - 1);
    text[sizeof(text) - 1] = '\0';
    log_line("%s\n", text);
    size_t len = strlen(s_console);
    CHECK(len == 255);
    CHECK(strncmp(s_console, text, 254) == 0);
    CHECK(s_console[len - 1] == '\n');
}

static int s_reenter;

static ssize_t reentrant_write(int handle, const void *buf, size_t n)
{
    ssize_t r = model_write(handle, buf, n);
    if (s_reenter) {
        s_reenter = 0;
        log_line("W (2) nested: second writer while the first holds the buffer\n");
    }
    return r;
}

static void test_a_second_writer_still_gets_a_line_out(void)
{
    static const console_log_ops_t ops = { .open = model_open, .write = reentrant_write };
    boot_6_1_1();
    CHECK_INT(console_log_open(&ops), 0);
    s_reenter = 1;
    log_line("E (1) first: holds the buffer\n");
    CHECK(strstr(s_console, "E (1) first: holds the buffer\n") == s_console);
    CHECK(strstr(s_console, "W (2) nested") != NULL);
    CHECK(s_console[strlen(s_console) - 1] == '\n');
}

static void test_failed_open_is_reported(void)
{
    boot_6_1_1();
    s_open_fails = 1;
    CHECK_INT(console_log_open(&s_ops), -EIO);
}

int main(void)
{
    test_stdout_lands_in_the_command_output_after_the_bind();
    test_log_reaches_the_console_after_the_bind();
    test_log_handle_is_in_no_native_fd();
    test_long_line_is_cut_and_ends_with_a_newline();
    test_a_full_klog_line_is_written_whole();
    test_a_second_writer_still_gets_a_line_out();
    test_failed_open_is_reported();
    return t_report("test_console_log");
}
