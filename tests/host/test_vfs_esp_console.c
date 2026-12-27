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

static int g_jtag_owned, g_jtag_reads, g_jtag_ioctls, g_jtag_waits;
int duneos_tty_jtag_read(void *b, size_t n) { (void)b; (void)n; g_jtag_reads++; return g_jtag_owned ? 5 : -ENXIO; }
int duneos_tty_jtag_ioctl(int c, void *a) { (void)c; (void)a; g_jtag_ioctls++; return g_jtag_owned ? 0 : -ENXIO; }
int duneos_tty_jtag_wait(uint32_t ms) { (void)ms; g_jtag_waits++; return g_jtag_owned ? 1 : -ENXIO; }

/* The USB Serial/JTAG port: silent for g_usj_idle looks, then one line typed on it. */
static bool g_usj_open;
static int  g_usj_idle, g_usj_writes;
int  duneos_hal_usj_open(void) { return 0; }
bool duneos_hal_usj_is_open(void) { return g_usj_open; }
bool duneos_hal_usj_readable(void) { return g_usj_open && g_usj_idle-- <= 0; }
int  duneos_hal_usj_take(void *b, size_t n) { (void)n; memcpy(b, "ls\r", 3); return 3; }
int  duneos_hal_usj_write(const void *b, size_t n)
{
    (void)b;
    if (!g_usj_open) return -ENODEV;
    g_usj_writes++;
    return (int)n;
}

static void reset(void)
{
    g_usj_idle = g_usj_writes = 0;
    g_jtag_reads = g_jtag_ioctls = g_jtag_waits = 0;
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

static void test_the_jtag_port(void)
{
    reset();
    int j = s_console_backend.open(NULL, "/dev/usbserjtag", O_RDWR, 0);
    int sec = s_console_backend.open(NULL, "/dev/secondary", O_RDWR, 0);
    int other = s_console_backend.open(NULL, "/dev/uart/1", O_RDWR, 0);
    char b[8];

    /* nobody claimed it: ESP-IDF's file serves every call, as before */
    g_jtag_owned = 0;
    CHECK_INT(s_console_backend.read(NULL, j, b, sizeof b), 0);
    CHECK_INT(g_real_reads, 1);
    CHECK_INT(s_console_backend.ioctl(NULL, j, 0x5401, b), 0);

    /* claimed: the terminal serves the reads, the ioctls and the waits of both files */
    g_jtag_owned = 1;
    CHECK_INT(s_console_backend.read(NULL, j, b, sizeof b), 5);
    CHECK_INT(s_console_backend.read(NULL, sec, b, sizeof b), 5);
    CHECK_INT(s_console_backend.ioctl(NULL, sec, 0x540E, NULL), 0);
    fd_set r;
    struct timeval tv = { 0, 100000 };
    FD_ZERO(&r);
    FD_SET(j, &r);
    CHECK_INT(s_console_backend.select(NULL, j + 1, &r, NULL, NULL, &tv), 1);
    CHECK(FD_ISSET(j, &r));
    CHECK_INT(g_real_reads, 1);

    /* a file that is not that port never reaches the terminal */
    int before = g_jtag_reads;
    s_console_backend.read(NULL, other, b, sizeof b);
    CHECK_INT(g_jtag_reads, before);

    /* a closed handle is forgotten */
    s_console_backend.close(NULL, j);
    before = g_jtag_reads;
    s_console_backend.read(NULL, j, b, sizeof b);
    CHECK_INT(g_jtag_reads, before);
    s_console_backend.close(NULL, sec);
    s_console_backend.close(NULL, other);
    g_jtag_owned = 0;
}

/* The kernel opened the port, no shell claimed it. */
static void test_the_open_port_serves_its_files(const char *path)
{
    reset();
    int j = s_console_backend.open(NULL, path, O_RDWR, 0);
    char b[8];
    CHECK_INT(s_console_backend.write(NULL, j, "x", 1), 1);
    CHECK_INT(g_real_writes, 1);

    g_usj_open = true;
    CHECK_INT(s_console_backend.write(NULL, j, "abc", 3), 3);
    CHECK_INT(g_usj_writes, 1);
    g_usj_idle = 3;
    CHECK_INT(s_console_backend.read(NULL, j, b, sizeof b), 3);
    CHECK(memcmp(b, "ls\n", 3) == 0);
    CHECK_INT(s_console_backend.read(NULL, j, b, 0), 0);
    g_flags = O_NONBLOCK;
    g_usj_idle = 1;
    CHECK_INT(s_console_backend.read(NULL, j, b, sizeof b), -EAGAIN);

    fd_set r;
    struct timeval tv = { 0, 20000 };
    FD_ZERO(&r);
    FD_SET(j, &r);
    g_usj_idle = 2;
    CHECK_INT(s_console_backend.select(NULL, j + 1, &r, NULL, NULL, &tv), 1);
    CHECK(FD_ISSET(j, &r));
    g_usj_idle = 1000;
    CHECK_INT(s_console_backend.select(NULL, j + 1, &r, NULL, NULL, &tv), 0);
    CHECK(!FD_ISSET(j, &r));
    CHECK_INT(g_real_reads + g_real_selects, 0);
    CHECK_INT(g_real_writes, 1);

    s_console_backend.close(NULL, j);
    s_console_backend.write(NULL, j, "x", 1);
    CHECK_INT(g_usj_writes, 1);
    g_usj_open = false;
}

/* /dev/console ends on the port on a board whose console it is, and nowhere else. */
static void test_the_console_file(void)
{
    reset();
    int c = s_console_backend.open(NULL, "/dev/console", O_WRONLY, 0);
    g_usj_open = true;
    CHECK_INT(s_console_backend.write(NULL, c, "abc", 3), 3);
    CHECK_INT(g_usj_writes, DUNEOS_CONSOLE_IS_USJ);
    s_console_backend.close(NULL, c);
    s_console_backend.write(NULL, c, "x", 1);
    CHECK_INT(g_usj_writes, DUNEOS_CONSOLE_IS_USJ);
    g_usj_open = false;
}

int main(void)
{
    test_the_jtag_port();
    test_the_open_port_serves_its_files("/dev/secondary");
    test_the_open_port_serves_its_files("/dev/usbserjtag");
    test_the_console_file();
#if !DUNEOS_CONSOLE_IS_USJ
    test_the_handle_table();
    test_reads_and_writes_go_to_the_hal();
    test_select();
#else
    (void)test_the_handle_table;
    (void)test_reads_and_writes_go_to_the_hal;
    (void)test_select;
#endif
    return t_report("test_vfs_esp_console");
}
