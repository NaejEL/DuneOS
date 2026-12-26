/* The console passthrough of platform/esp_idf/duneos_entry/vfs_esp.c, compiled as shipped over
 * fakes of the libc originals and of the HAL's console calls: the table of console handles
 * (the ninth open is refused, a closed handle is forgotten), which handles go to the HAL's ring,
 * and what select() answers when a console read end and a write end are both asked about. */
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "tassert.h"
#include "vfs_esp.c"

static struct _reent g_reent;
struct _reent *__getreent(void) { return &g_reent; }

static int  g_next_fd = 10, g_closed = -1, g_flags;
static int  g_real_reads, g_real_writes, g_real_selects, g_hal_reads, g_hal_writes;
static bool g_hal_nonblock;
static int  g_hal_enodev;
static int  g_wait_up, g_wait_calls;
static uint32_t g_wait_ms;

int __real__open_r(struct _reent *r, const char *p, int f, int m) { (void)r; (void)p; (void)f; (void)m; return g_next_fd++; }
int __real__close_r(struct _reent *r, int fd) { (void)r; g_closed = fd; return 0; }
ssize_t __real__read_r(struct _reent *r, int fd, void *b, size_t n) { (void)r; (void)fd; (void)b; (void)n; g_real_reads++; return 0; }
ssize_t __real__write_r(struct _reent *r, int fd, const void *b, size_t n) { (void)r; (void)fd; (void)b; g_real_writes++; return (ssize_t)n; }
off_t __real__lseek_r(struct _reent *r, int fd, off_t o, int w) { (void)r; (void)fd; (void)w; return o; }
int __real__fstat_r(struct _reent *r, int fd, struct stat *s) { (void)r; (void)fd; (void)s; return 0; }
int __real__fcntl_r(struct _reent *r, int fd, int c, int a) { (void)r; (void)fd; (void)c; (void)a; return g_flags; }
int __real__stat_r(struct _reent *r, const char *p, struct stat *s) { (void)r; (void)p; (void)s; return 0; }
int __real__unlink_r(struct _reent *r, const char *p) { (void)r; (void)p; return 0; }
int __real__rename_r(struct _reent *r, const char *a, const char *b) { (void)r; (void)a; (void)b; return 0; }
int __real_mkdir(const char *p, mode_t m) { (void)p; (void)m; return 0; }
int __real_rmdir(const char *p) { (void)p; return 0; }
DIR *__real_opendir(const char *p) { (void)p; return NULL; }
struct dirent *__real_readdir(DIR *d) { (void)d; return NULL; }
int __real_closedir(DIR *d) { (void)d; return 0; }
int __real_ioctl(int fd, int c, ...) { (void)fd; (void)c; return 0; }
int __real_fsync(int fd) { (void)fd; return 0; }
int __real_select(int n, fd_set *r, fd_set *w, fd_set *e, struct timeval *t) { (void)n; (void)r; (void)w; (void)e; (void)t; g_real_selects++; return 0; }

int duneos_hal_uart_console_read(void *b, size_t n, bool nonblock)
{
    (void)b; (void)n;
    g_hal_reads++;
    g_hal_nonblock = nonblock;
    if (g_hal_enodev) { errno = ENODEV; return -1; }
    return 3;
}
int duneos_hal_uart_console_write(const void *b, size_t n)
{
    (void)b; (void)n;
    g_hal_writes++;
    if (g_hal_enodev) { errno = ENODEV; return -1; }
    return (int)n;
}
int duneos_hal_uart_console_wait(uint32_t ms)
{
    g_wait_calls++;
    g_wait_ms = ms;
    if (g_hal_enodev) { errno = ENODEV; return -1; }
    return g_wait_up;
}

static void reset(void)
{
    g_real_reads = g_real_writes = g_real_selects = g_hal_reads = g_hal_writes = 0;
    g_wait_calls = 0;
    g_hal_enodev = 0;
    g_flags = 0;
}

static void test_the_handle_table(void)
{
    int h[8];
    for (int i = 0; i < 8; i++) {
        h[i] = s_console_backend.open(NULL, "/dev/console", O_RDONLY, 0);
        CHECK(h[i] >= 0);
    }
    g_closed = -1;
    int ninth = g_next_fd;
    CHECK_INT(s_console_backend.open(NULL, "/dev/console", O_RDONLY, 0), -EMFILE);
    CHECK_INT(g_closed, ninth);
    CHECK(!is_console_handle(ninth));

    CHECK_INT(s_console_backend.close(NULL, h[3]), 0);
    CHECK(!is_console_handle(h[3]));
    int again = s_console_backend.open(NULL, "/dev/uart/0", O_RDWR, 0);
    CHECK(again >= 0 && is_console_handle(again));
    CHECK_INT(s_console_backend.close(NULL, again), 0);
    for (int i = 0; i < 8; i++)
        if (i != 3)
            s_console_backend.close(NULL, h[i]);

    int other = s_console_backend.open(NULL, "/dev/uart/1", O_RDWR, 0);
    CHECK(other >= 0 && !is_console_handle(other));
    int sec = s_console_backend.open(NULL, "/dev/secondary", O_RDWR, 0);
    CHECK(sec >= 0 && !is_console_handle(sec));
}

static void test_reads_and_writes_go_to_the_hal(void)
{
    reset();
    int c = s_console_backend.open(NULL, "/dev/console", O_RDONLY, 0);
    char b[8];
    CHECK_INT(s_console_backend.read(NULL, c, b, sizeof b), 3);
    CHECK_INT(g_hal_reads, 1);
    CHECK(!g_hal_nonblock);
    g_flags = O_NONBLOCK;
    CHECK_INT(s_console_backend.read(NULL, c, b, sizeof b), 3);
    CHECK(g_hal_nonblock);
    CHECK_INT(s_console_backend.write(NULL, c, "abc", 3), 3);
    CHECK_INT(g_hal_writes, 1);
    CHECK_INT(g_real_reads + g_real_writes, 0);

    g_hal_enodev = 1;
    CHECK_INT(s_console_backend.read(NULL, c, b, sizeof b), 0);
    CHECK_INT(s_console_backend.write(NULL, c, "abc", 3), 3);
    CHECK_INT(g_real_reads, 1);
    CHECK_INT(g_real_writes, 1);

    int plain = s_console_backend.open(NULL, "/dev/secondary", O_RDWR, 0);
    reset();
    s_console_backend.read(NULL, plain, b, sizeof b);
    s_console_backend.write(NULL, plain, "x", 1);
    CHECK_INT(g_hal_reads + g_hal_writes, 0);
    CHECK_INT(g_real_reads + g_real_writes, 2);
    s_console_backend.close(NULL, c);
    s_console_backend.close(NULL, plain);
}

static void test_select(void)
{
    reset();
    int c = s_console_backend.open(NULL, "/dev/console", O_RDONLY, 0);
    struct timeval tv = { .tv_sec = 2, .tv_usec = 500000 };
    fd_set r, w, e;

    FD_ZERO(&r); FD_ZERO(&w); FD_ZERO(&e);
    FD_SET(c, &r);
    g_wait_up = 1;
    CHECK_INT(s_console_backend.select(NULL, c + 1, &r, NULL, NULL, &tv), 1);
    CHECK_INT(g_wait_ms, 2500);
    CHECK(FD_ISSET(c, &r));

    FD_ZERO(&r);
    FD_SET(c, &r);
    CHECK_INT(s_console_backend.select(NULL, c + 1, &r, NULL, NULL, NULL), 1);
    CHECK_INT(g_wait_ms, UINT32_MAX);

    FD_ZERO(&r); FD_ZERO(&w);
    FD_SET(c, &r);
    FD_SET(c, &w);
    g_wait_up = 0;
    g_wait_ms = 99;
    CHECK_INT(s_console_backend.select(NULL, c + 1, &r, &w, &e, &tv), 1);
    CHECK_INT(g_wait_ms, 0);
    CHECK(!FD_ISSET(c, &r));
    CHECK(FD_ISSET(c, &w));

    FD_ZERO(&r); FD_ZERO(&w);
    FD_SET(c, &r);
    FD_SET(c, &w);
    g_wait_up = 1;
    CHECK_INT(s_console_backend.select(NULL, c + 1, &r, &w, NULL, NULL), 2);

    FD_ZERO(&r);
    FD_SET(c, &r);
    g_hal_enodev = 1;
    CHECK_INT(s_console_backend.select(NULL, c + 1, &r, NULL, NULL, &tv), 0);
    CHECK_INT(g_real_selects, 1);

    int plain = s_console_backend.open(NULL, "/dev/secondary", O_RDWR, 0);
    FD_ZERO(&r);
    FD_SET(plain, &r);
    reset();
    s_console_backend.select(NULL, plain + 1, &r, NULL, NULL, &tv);
    CHECK_INT(g_real_selects, 1);
    CHECK_INT(g_wait_calls, 0);
}

int main(void)
{
    test_the_handle_table();
    test_reads_and_writes_go_to_the_hal();
    test_select();
    return t_report("test_vfs_esp_console");
}
