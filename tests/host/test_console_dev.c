/*
 * The console as files (platform/esp_idf/duneos_entry/console_dev.c, shipped), over fakes of the
 * ports. Built for the four consoles a board can have: a UART, the USB Serial/JTAG port, that
 * port beside no other, and none.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "tassert.h"

static int fake_open(const char *path, int flags);
#define open(path, flags) fake_open(path, flags)
#include "console_dev.c"
#undef open

/* ---- the UART: what it took, and what a read or a wait gives ---- */

static struct {
    bool     open;
    char     out[256], rom[256];
    int      bytes, waits;
    bool     nonblock;
    uint32_t ms;
} u;

static void add(char *to, const void *p, size_t n) { strncat(to, p, n); }

int duneos_hal_uart_console_write(const void *b, size_t n)
{
    if (!u.open) { errno = ENODEV; return -1; }
    add(u.out, b, n);
    return (int)n;
}
int duneos_hal_uart_console_read(void *b, size_t n, bool nonblock)
{
    u.nonblock = nonblock;
    if (!u.open) { errno = ENODEV; return -1; }
    if (!u.bytes) { errno = EWOULDBLOCK; return -1; }
    int k = (int)n < u.bytes ? (int)n : u.bytes;
    memset(b, 'u', (size_t)k);
    u.bytes -= k;
    return k;
}
int duneos_hal_uart_console_wait(uint32_t ms)
{
    u.waits++;
    u.ms = ms;
    if (!u.open) { errno = ENODEV; return -1; }
    return u.bytes > 0;
}
void esp_rom_output_putc(char c) { add(u.rom, &c, 1); }

/* ---- the USB port, and the terminal of the shell on it ---- */

static struct {
    bool open;
    int  idle;           /* looks before a line is there */
    char out[256], closed[256];
} j;
static bool s_owned;

bool duneos_hal_usj_is_open(void) { return j.open; }
bool duneos_hal_usj_readable(void) { return j.open && j.idle-- <= 0; }
int  duneos_hal_usj_take(void *b, size_t n) { (void)n; memcpy(b, "ls\r", 3); return 3; }
int  duneos_hal_usj_write(const void *b, size_t n)
{
    if (!j.open) return -ENODEV;
    add(j.out, b, n);
    return (int)n;
}
void duneos_hal_usj_write_closed(const void *b, size_t n) { add(j.closed, b, n); }

int duneos_tty_jtag_read(void *b, size_t n) { (void)b; (void)n; return s_owned ? 5 : -ENXIO; }
int duneos_tty_jtag_ioctl(int c, void *a) { (void)c; (void)a; return s_owned ? 0 : -ENXIO; }
int duneos_tty_jtag_wait(uint32_t ms) { (void)ms; return s_owned ? 1 : -ENXIO; }

#define BE s_console_backend

static char s_opened[128];
static int fake_open(const char *path, int flags)
{
    size_t at = strlen(s_opened);
    snprintf(s_opened + at, sizeof(s_opened) - at, "%s:%s ", path, flags == O_RDONLY ? "r" : "w");
    return BE.open(NULL, path, flags, 0);
}

static void reset(void)
{
    memset(&u, 0, sizeof u);
    memset(&j, 0, sizeof j);
    s_owned = false;
}

/* ---- tests ---- */

static void test_stdio_at_the_start(void)
{
    duneos_console_stdio_open();
    CHECK_STR(s_opened, "/dev/console:r /dev/console:w /dev/console:w ");
    CHECK(kind_of(0) == CONSOLE && kind_of(1) == CONSOLE && kind_of(2) == CONSOLE);
    for (int h = 0; h < 3; h++) CHECK_INT(BE.close(NULL, h), 0);
    CHECK_INT(BE.close(NULL, 0), -EBADF);
}

static void test_where_the_text_goes(void)
{
    reset();
    int c = BE.open(NULL, "/dev/console", O_WRONLY, 0);
    CHECK_INT(BE.write(NULL, c, "a\n", 2), 2);
    CHECK_STR(u.rom, CONSOLE_ON_UART ? "a\n" : "");
    CHECK_STR(j.closed, CONSOLE_ON_USJ ? "a\n" : "");
    u.open = j.open = true;
    CHECK_INT(BE.write(NULL, c, "b", 1), 1);
    CHECK_STR(u.out, CONSOLE_ON_UART ? "b" : "");
    CHECK_STR(j.out, CONSOLE_ON_USJ ? "b" : "");
    CHECK_STR(u.rom, CONSOLE_ON_UART ? "a\n" : "");
    BE.close(NULL, c);
    CHECK_INT(BE.write(NULL, c, "b", 1), -EBADF);
    CHECK_INT(BE.read(NULL, c, NULL, 1), -EBADF);
}

static void test_the_names(void)
{
    int h = BE.open(NULL, "/dev/uart/0", O_RDWR, 0);
    CHECK(CONSOLE_ON_UART ? h >= 0 : h == -ENOENT);
    if (h >= 0) BE.close(NULL, h);
    CHECK_INT(BE.open(NULL, "/dev/uart/1", O_RDWR, 0), -ENOENT);
    CHECK_INT(BE.open(NULL, "/dev/uart", O_RDWR, 0), -ENOENT);
    h = BE.open(NULL, CONSOLE_USJ_PATH, O_RDWR, 0);
    CHECK(CONSOLE_ON_USJ ? h >= 0 : h == -ENOENT);
    if (h >= 0) BE.close(NULL, h);
    struct stat st;
    CHECK_INT(BE.stat(NULL, "/dev/console", &st), 0);
    CHECK(S_ISCHR(st.st_mode));
    CHECK_INT(BE.stat(NULL, "/dev/uart/7", &st), -ENOENT);

    int all[FILES];
    for (int i = 0; i < FILES; i++) CHECK((all[i] = BE.open(NULL, "/dev/console", O_RDONLY, 0)) >= 0);
    CHECK_INT(BE.open(NULL, "/dev/console", O_RDONLY, 0), -EMFILE);
    CHECK_INT(BE.fstat(NULL, all[3], &st), 0);
    CHECK(S_ISCHR(st.st_mode));
    CHECK_INT(BE.fcntl(NULL, all[3], F_SETFL, O_NONBLOCK), 0);
    CHECK_INT(BE.fcntl(NULL, all[3], F_GETFL, 0), O_NONBLOCK);
    CHECK_INT(BE.fcntl(NULL, all[4], F_GETFL, 0), 0);
    CHECK_INT(BE.ioctl(NULL, all[3], 0x5401, NULL), -ENOTTY);
    for (int i = 0; i < FILES; i++) CHECK_INT(BE.close(NULL, all[i]), 0);
}

#if CONSOLE_ON_UART
static void test_a_uart_console_is_read(void)
{
    reset();
    int c = BE.open(NULL, "/dev/console", O_RDONLY, 0);
    char b[8];
    CHECK_INT(BE.read(NULL, c, b, sizeof b), -EAGAIN);       /* not open yet */
    u.open = true;
    u.bytes = 3;
    CHECK_INT(BE.read(NULL, c, b, sizeof b), 3);
    CHECK(!u.nonblock);
    BE.fcntl(NULL, c, F_SETFL, O_NONBLOCK);
    CHECK_INT(BE.read(NULL, c, b, sizeof b), -EWOULDBLOCK);
    CHECK(u.nonblock);

    struct timeval tv = { 2, 500000 };
    fd_set r, w, e;
    FD_ZERO(&r); FD_ZERO(&w); FD_ZERO(&e);
    FD_SET(c, &r);
    u.bytes = 1;
    CHECK_INT(BE.select(NULL, c + 1, &r, NULL, NULL, &tv), 1);
    CHECK_INT(u.ms, 2500);
    CHECK(FD_ISSET(c, &r));
    u.bytes = 0;
    CHECK_INT(BE.select(NULL, c + 1, &r, NULL, NULL, &tv), 0);
    CHECK(!FD_ISSET(c, &r));

    /* a write end is ready at once: the answer is due now */
    FD_SET(c, &r); FD_SET(c, &w); FD_SET(c, &e);
    CHECK_INT(BE.select(NULL, c + 1, &r, &w, &e, &tv), 1);
    CHECK_INT(u.ms, 0);
    CHECK(!FD_ISSET(c, &r) && FD_ISSET(c, &w) && !FD_ISSET(c, &e));
    u.bytes = 1;
    FD_SET(c, &r);
    CHECK_INT(BE.select(NULL, c + 1, &r, &w, NULL, NULL), 2);
    BE.close(NULL, c);
}
#endif

#if CONSOLE_ON_USJ
static void test_the_usb_port(void)
{
    reset();
    int h = BE.open(NULL, CONSOLE_USJ_PATH, O_RDWR, 0);
    char b[8];
    struct timeval tv = { 0, 20000 };
    fd_set r;
    CHECK_INT(BE.read(NULL, h, b, sizeof b), -EAGAIN);
    FD_ZERO(&r); FD_SET(h, &r);
    CHECK_INT(BE.select(NULL, h + 1, &r, NULL, NULL, &tv), 0);

    /* open, and no shell claimed it */
    j.open = true;
    j.idle = 3;
    CHECK_INT(BE.read(NULL, h, b, sizeof b), 3);
    CHECK(memcmp(b, "ls\n", 3) == 0);
    CHECK_INT(BE.read(NULL, h, b, 0), 0);
    BE.fcntl(NULL, h, F_SETFL, O_NONBLOCK);
    j.idle = 1;
    CHECK_INT(BE.read(NULL, h, b, sizeof b), -EAGAIN);
    j.idle = 2;
    FD_ZERO(&r); FD_SET(h, &r);
    CHECK_INT(BE.select(NULL, h + 1, &r, NULL, NULL, &tv), 1);
    j.idle = 1000;
    CHECK_INT(BE.select(NULL, h + 1, &r, NULL, NULL, &tv), 0);
    CHECK(!FD_ISSET(h, &r));
    CHECK_INT(BE.ioctl(NULL, h, 0x5401, b), -ENOTTY);

    /* claimed: the terminal serves the reads, the waits and the ioctls */
    s_owned = true;
    CHECK_INT(BE.read(NULL, h, b, sizeof b), 5);
    CHECK_INT(BE.ioctl(NULL, h, 0x5401, b), 0);
    FD_SET(h, &r);
    CHECK_INT(BE.select(NULL, h + 1, &r, NULL, NULL, &tv), 1);
    CHECK_INT(BE.write(NULL, h, "x", 1), 1);
    CHECK_STR(j.out, "x");
    CHECK_STR(u.out, "");
    BE.close(NULL, h);
}
#endif

#if !CONSOLE_ON_UART && !CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
static void test_a_console_with_no_input_is_at_its_end(void)
{
    reset();
    int c = BE.open(NULL, "/dev/console", O_RDONLY, 0);
    char b[8];
    fd_set r;
    FD_ZERO(&r); FD_SET(c, &r);
    CHECK_INT(BE.read(NULL, c, b, sizeof b), 0);
    CHECK_INT(BE.select(NULL, c + 1, &r, NULL, NULL, NULL), 1);
    BE.close(NULL, c);
}
#endif

int main(void)
{
    test_stdio_at_the_start();
    test_where_the_text_goes();
    test_the_names();
#if CONSOLE_ON_UART
    test_a_uart_console_is_read();
#endif
#if CONSOLE_ON_USJ
    test_the_usb_port();
#endif
#if !CONSOLE_ON_UART && !CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
    test_a_console_with_no_input_is_at_its_end();
#endif
    return t_report("test_console_dev");
}
