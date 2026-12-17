/*
 * 24.12 — termios on /dev/uart*: the values, the mapping to the HAL's line
 * settings, the TCGETS family's dispatch, and the libdune wrappers, all from
 * the SHIPPED sources (duneos/termios.h, termios_dev.c, libdune_termios.c).
 * ioctl() is defined here, so each wrapper's request and argument are seen.
 */

#include "termios_dev.h"
#include "tassert.h"

#include <assert.h>
#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <string.h>

/* ----- the stub the libdune wrappers call --------------------------------- */

static unsigned long g_req;
static void         *g_arg;
static int           g_calls;
static int           g_ret;

int ioctl(int fd, unsigned long req, ...)
{
    va_list ap;
    va_start(ap, req);
    g_arg = va_arg(ap, void *);
    va_end(ap);
    (void)fd;
    g_req = req;
    g_calls++;
    return g_ret;
}

/* ----- the values are Linux's --------------------------------------------- */

static_assert(NCCS == 32, "NCCS");
static_assert(VTIME == 5 && VMIN == 6, "VTIME / VMIN");
static_assert(CSIZE == 060 && CS8 == 060, "CSIZE / CS8");
static_assert(CSTOPB == 0100 && CREAD == 0200, "CSTOPB / CREAD");
static_assert(PARENB == 0400 && PARODD == 01000 && CLOCAL == 04000, "parity / CLOCAL");
static_assert(CRTSCTS == 020000000000u, "CRTSCTS");
static_assert(BOTHER == 010000 && B9600 == 015 && B115200 == 010002, "speed codes");
static_assert(TCGETS == 0x5401 && TCSETS == 0x5402 && TCSETSW == 0x5403 &&
              TCSETSF == 0x5404 && TCSBRK == 0x5409 && TCFLSH == 0x540B, "ioctls");
static_assert(sizeof(struct termios) == 60, "struct termios size");
static_assert(offsetof(struct termios, c_ispeed) == 52, "c_ispeed offset");

/* ----- libdune's, linked in below ----------------------------------------- */

int tcgetattr(int fd, struct termios *t);
int tcsetattr(int fd, int optional_actions, const struct termios *t);
int tcflush(int fd, int queue_selector);
int tcdrain(int fd);
speed_t cfgetispeed(const struct termios *t);
speed_t cfgetospeed(const struct termios *t);
int cfsetispeed(struct termios *t, speed_t speed);
int cfsetospeed(struct termios *t, speed_t speed);
int cfsetspeed(struct termios *t, speed_t speed);
void cfmakeraw(struct termios *t);

static void test_speed_table(void)
{
    CHECK_INT(duneos_termios_code_rate(B9600), 9600);
    CHECK_INT(duneos_termios_code_rate(B115200), 115200);
    CHECK_INT(duneos_termios_code_rate(B4000000), 4000000);
    CHECK_INT(duneos_termios_code_rate(BOTHER), 0);
    CHECK_INT(duneos_termios_code_rate(B0), 0);
    CHECK_INT(duneos_termios_rate_code(9600), B9600);
    CHECK_INT(duneos_termios_rate_code(115200), B115200);
    CHECK_INT(duneos_termios_rate_code(256000), BOTHER);
    for (size_t i = 0; i < DUNEOS_TERMIOS_NSPEEDS; i++)
        CHECK_INT(duneos_termios_rate_code(k_duneos_termios_speeds[i].rate),
                  k_duneos_termios_speeds[i].code);
}

static duneos_hal_uart_line_t line_of(tcflag_t cflag, speed_t ospeed)
{
    struct termios t;
    memset(&t, 0, sizeof(t));
    t.c_cflag  = cflag;
    t.c_ospeed = ospeed;
    duneos_hal_uart_line_t l = { 0 };
    int rc = duneos_termios_to_line(&t, &l);
    CHECK_INT(rc, 0);
    return l;
}

static void test_framing(void)
{
    static const struct { tcflag_t cs; int bits; } sizes[] = {
        { CS5, 5 }, { CS6, 6 }, { CS7, 7 }, { CS8, 8 },
    };
    for (unsigned i = 0; i < 4; i++)
        CHECK_INT(line_of(sizes[i].cs | B9600, 0).data_bits, sizes[i].bits);

    CHECK_INT(line_of(CS8 | B9600, 0).parity, DUNEOS_HAL_UART_PARITY_NONE);
    CHECK_INT(line_of(CS8 | PARENB | B9600, 0).parity, DUNEOS_HAL_UART_PARITY_EVEN);
    CHECK_INT(line_of(CS8 | PARENB | PARODD | B9600, 0).parity, DUNEOS_HAL_UART_PARITY_ODD);
    /* PARODD without PARENB selects nothing. */
    CHECK_INT(line_of(CS8 | PARODD | B9600, 0).parity, DUNEOS_HAL_UART_PARITY_NONE);

    CHECK_INT(line_of(CS8 | B9600, 0).stop_bits, 1);
    CHECK_INT(line_of(CS8 | CSTOPB | B9600, 0).stop_bits, 2);
    CHECK(!line_of(CS8 | B9600, 0).rts_cts);
    CHECK(line_of(CS8 | CRTSCTS | B9600, 0).rts_cts);
}

static void test_rates(void)
{
    CHECK_INT(line_of(CS8 | B9600, 0).baud_rate, 9600);
    CHECK_INT(line_of(CS8 | B115200, 0).baud_rate, 115200);
    CHECK_INT(line_of(CS8 | BOTHER, 256000).baud_rate, 256000);
}

static void test_refusals(void)
{
    struct termios t;
    duneos_hal_uart_line_t l;

    memset(&t, 0, sizeof(t));
    t.c_cflag = CS8 | CMSPAR | B9600;
    CHECK_INT(duneos_termios_to_line(&t, &l), -EINVAL);

    t.c_cflag = CS8 | B0;
    CHECK_INT(duneos_termios_to_line(&t, &l), -EINVAL);

    t.c_cflag = CS8 | BOTHER;
    t.c_ospeed = 0;
    CHECK_INT(duneos_termios_to_line(&t, &l), -EINVAL);

    /* Input and output rates that disagree. */
    memset(&t, 0, sizeof(t));
    CHECK_INT(cfsetospeed(&t, B115200), 0);
    CHECK_INT(cfsetispeed(&t, B9600), 0);
    CHECK_INT(duneos_termios_to_line(&t, &l), -EINVAL);
    CHECK_INT(cfsetispeed(&t, B115200), 0);
    CHECK_INT(duneos_termios_to_line(&t, &l), 0);
    CHECK_INT(cfsetispeed(&t, B0), 0);
    CHECK_INT(duneos_termios_to_line(&t, &l), 0);
}

static void test_from_line(void)
{
    const duneos_hal_uart_line_t boot = { 256000, 8, DUNEOS_HAL_UART_PARITY_NONE, 1, false };
    struct termios t;
    duneos_termios_from_line(&boot, &t);

    CHECK_INT(t.c_cflag & CSIZE, CS8);
    CHECK(!(t.c_cflag & PARENB));
    CHECK(!(t.c_cflag & CSTOPB));
    CHECK_INT(t.c_cflag & CBAUD, BOTHER);
    CHECK_INT(t.c_ospeed, 256000);
    CHECK_INT(t.c_ispeed, 256000);
    CHECK_INT(t.c_cc[VMIN], 0);
    CHECK_INT(t.c_cc[VTIME], 1);
    CHECK((t.c_cflag & (CREAD | CLOCAL)) == (CREAD | CLOCAL));
    CHECK_INT(t.c_iflag | t.c_oflag | t.c_lflag, 0);

    const duneos_hal_uart_line_t std = { 115200, 7, DUNEOS_HAL_UART_PARITY_ODD, 2, false };
    duneos_termios_from_line(&std, &t);
    CHECK_INT(t.c_cflag & CBAUD, B115200);
    CHECK_INT(t.c_cflag & CSIZE, CS7);
    CHECK((t.c_cflag & (PARENB | PARODD | CSTOPB)) == (PARENB | PARODD | CSTOPB));

    duneos_hal_uart_line_t back;
    CHECK_INT(duneos_termios_to_line(&t, &back), 0);
    CHECK_INT(back.baud_rate, 115200);
    CHECK_INT(back.data_bits, 7);
    CHECK_INT(back.parity, DUNEOS_HAL_UART_PARITY_ODD);
    CHECK_INT(back.stop_bits, 2);
}

static void test_cf_functions(void)
{
    struct termios t;
    memset(&t, 0, sizeof(t));

    CHECK_INT(cfsetspeed(&t, B115200), 0);
    CHECK_INT(cfgetospeed(&t), B115200);
    CHECK_INT(cfgetispeed(&t), B115200);
    CHECK_INT(t.c_ospeed, 115200);
    CHECK_INT(t.c_ispeed, 115200);

    CHECK_INT(cfsetospeed(&t, B9600), 0);
    CHECK_INT(cfgetospeed(&t), B9600);
    CHECK_INT(cfgetispeed(&t), B9600);

    CHECK_INT(cfsetispeed(&t, B19200), 0);
    CHECK_INT(cfgetispeed(&t), B19200);
    CHECK_INT(cfgetospeed(&t), B9600);

    errno = 0;
    CHECK_INT(cfsetospeed(&t, 0007777), -1);
    CHECK_INT(errno, EINVAL);
    errno = 0;
    CHECK_INT(cfsetspeed(&t, 0007777), -1);
    CHECK_INT(errno, EINVAL);

    CHECK_INT(cfsetospeed(&t, BOTHER), 0);
    t.c_ospeed = 256000;
    CHECK_INT(cfgetospeed(&t), BOTHER);
}

static void test_cfmakeraw(void)
{
    struct termios t;
    memset(&t, 0xff, sizeof(t));
    cfmakeraw(&t);

    CHECK_INT(t.c_iflag & (IGNBRK | BRKINT | PARMRK | ISTRIP | INLCR | IGNCR | ICRNL | IXON), 0);
    CHECK_INT(t.c_oflag & OPOST, 0);
    CHECK_INT(t.c_lflag & (ECHO | ECHONL | ICANON | ISIG | IEXTEN), 0);
    CHECK_INT(t.c_cflag & PARENB, 0);
    CHECK_INT(t.c_cflag & CSIZE, CS8);
    /* What the man page does not name is left alone. */
    CHECK((t.c_iflag & IXOFF) != 0);
    CHECK((t.c_cflag & CSTOPB) != 0);
}

/* ----- the dispatch ------------------------------------------------------- */

typedef struct {
    duneos_hal_uart_line_t line;
    int applies, drains, flushes;
    int apply_rc, drain_rc;
    int log[8], nlog;
} fake_t;

static int f_apply(void *c, const duneos_hal_uart_line_t *l)
{
    fake_t *f = c;
    f->applies++;
    f->log[f->nlog++] = 'a';
    if (f->apply_rc == 0) f->line = *l;
    return f->apply_rc;
}

static int f_flush(void *c)
{
    fake_t *f = c;
    f->flushes++;
    f->log[f->nlog++] = 'f';
    return 0;
}

static int f_drain(void *c)
{
    fake_t *f = c;
    f->drains++;
    f->log[f->nlog++] = 'd';
    return f->drain_rc;
}

static bool refuse(const void *p, size_t n) { (void)p; (void)n; return false; }

static const duneos_termios_ops_t k_ops = {
    .apply = f_apply, .flush_rx = f_flush, .drain = f_drain,
};

static void test_dispatch(void)
{
    fake_t f;
    struct termios state, t;
    const duneos_hal_uart_line_t boot = { 256000, 8, DUNEOS_HAL_UART_PARITY_NONE, 1, false };

    memset(&f, 0, sizeof(f));
    duneos_termios_from_line(&boot, &state);

    CHECK_INT(duneos_termios_ioctl(&state, &k_ops, &f, TCGETS, &t), 0);
    CHECK(memcmp(&t, &state, sizeof(t)) == 0);

    t.c_cflag = (t.c_cflag & ~(tcflag_t)(CBAUD)) | B115200;
    t.c_ospeed = 0;
    CHECK_INT(duneos_termios_ioctl(&state, &k_ops, &f, TCSETS, &t), 0);
    CHECK_INT(f.applies, 1);
    CHECK_INT(f.line.baud_rate, 115200);
    CHECK_INT(f.drains + f.flushes, 0);
    CHECK_INT(state.c_cflag & CBAUD, B115200);
    CHECK_INT(state.c_ospeed, 115200);

    memset(&f.log, 0, sizeof(f.log));
    f.nlog = 0;
    CHECK_INT(duneos_termios_ioctl(&state, &k_ops, &f, TCSETSW, &t), 0);
    CHECK_INT(f.nlog, 2);
    CHECK(f.log[0] == 'd' && f.log[1] == 'a');

    f.nlog = 0;
    CHECK_INT(duneos_termios_ioctl(&state, &k_ops, &f, TCSETSF, &t), 0);
    CHECK_INT(f.nlog, 3);
    CHECK(f.log[0] == 'd' && f.log[1] == 'f' && f.log[2] == 'a');

    /* A refused setting touches nothing: no drain, no flush, no apply. */
    int applies = f.applies, drains = f.drains;
    struct termios bad = t;
    bad.c_cflag |= CMSPAR;
    CHECK_INT(duneos_termios_ioctl(&state, &k_ops, &f, TCSETSF, &bad), -EINVAL);
    CHECK_INT(f.applies, applies);
    CHECK_INT(f.drains, drains);

    /* A line the hardware refuses leaves the stored termios alone. */
    struct termios before = state;
    f.apply_rc = -EINVAL;
    t.c_cflag = (t.c_cflag & ~(tcflag_t)CBAUD) | B9600;
    CHECK_INT(duneos_termios_ioctl(&state, &k_ops, &f, TCSETS, &t), -EINVAL);
    CHECK(memcmp(&before, &state, sizeof(state)) == 0);
    f.apply_rc = 0;

    f.drain_rc = -ETIMEDOUT;
    CHECK_INT(duneos_termios_ioctl(&state, &k_ops, &f, TCSETSW, &t), -ETIMEDOUT);
    CHECK(memcmp(&before, &state, sizeof(state)) == 0);
    f.drain_rc = 0;
}

static void test_flush_and_break(void)
{
    fake_t f;
    struct termios state;
    memset(&f, 0, sizeof(f));
    memset(&state, 0, sizeof(state));

    CHECK_INT(duneos_termios_ioctl(&state, &k_ops, &f, TCFLSH, (void *)(intptr_t)TCIFLUSH), 0);
    CHECK_INT(f.flushes, 1);
    CHECK_INT(duneos_termios_ioctl(&state, &k_ops, &f, TCFLSH, (void *)(intptr_t)TCIOFLUSH), 0);
    CHECK_INT(f.flushes, 2);
    CHECK_INT(duneos_termios_ioctl(&state, &k_ops, &f, TCFLSH, (void *)(intptr_t)TCOFLUSH), 0);
    CHECK_INT(f.flushes, 2);
    CHECK_INT(duneos_termios_ioctl(&state, &k_ops, &f, TCFLSH, (void *)(intptr_t)7), -EINVAL);

    CHECK_INT(duneos_termios_ioctl(&state, &k_ops, &f, TCSBRK, (void *)(intptr_t)1), 0);
    CHECK_INT(f.drains, 1);
    CHECK_INT(duneos_termios_ioctl(&state, &k_ops, &f, TCSBRK, (void *)(intptr_t)0), -EINVAL);

    CHECK_INT(duneos_termios_ioctl(&state, &k_ops, &f, 0x5413, NULL), -ENOTTY);
    CHECK_INT(duneos_termios_ioctl(&state, &k_ops, &f, (int)0x80016b01u, NULL), -ENOTTY);
}

static void test_no_wire_port(void)
{
    /* ttyUSB0: no hooks, the value is stored and read back. */
    static const duneos_termios_ops_t usb = { 0 };
    struct termios state, t;
    const duneos_hal_uart_line_t boot = { 115200, 8, DUNEOS_HAL_UART_PARITY_NONE, 1, false };
    duneos_termios_from_line(&boot, &state);

    CHECK_INT(duneos_termios_ioctl(&state, &usb, NULL, TCGETS, &t), 0);
    CHECK_INT(t.c_cflag & CBAUD, B115200);

    CHECK_INT(cfsetspeed(&t, B9600), 0);
    CHECK_INT(duneos_termios_ioctl(&state, &usb, NULL, TCSETS, &t), 0);
    CHECK_INT(duneos_termios_ioctl(&state, &usb, NULL, TCSETSF, &t), 0);
    CHECK_INT(duneos_termios_ioctl(&state, &usb, NULL, TCSBRK, (void *)(intptr_t)1), 0);
    CHECK_INT(duneos_termios_ioctl(&state, &usb, NULL, TCFLSH, (void *)(intptr_t)TCIOFLUSH), 0);

    memset(&t, 0, sizeof(t));
    CHECK_INT(duneos_termios_ioctl(&state, &usb, NULL, TCGETS, &t), 0);
    CHECK_INT(t.c_cflag & CBAUD, B9600);
}

static void test_arg_pointers(void)
{
    static const duneos_termios_ops_t guarded = {
        .arg_readable = refuse, .arg_writable = refuse,
    };
    struct termios state, t;
    memset(&state, 0, sizeof(state));
    memset(&t, 0, sizeof(t));
    CHECK_INT(duneos_termios_ioctl(&state, &guarded, NULL, TCGETS, &t), -EFAULT);
    CHECK_INT(duneos_termios_ioctl(&state, &guarded, NULL, TCSETS, &t), -EFAULT);
}

/* ----- libdune over ioctl ------------------------------------------------- */

static void test_libdune_wrappers(void)
{
    struct termios t;

    g_ret = 0; g_calls = 0;
    CHECK_INT(tcgetattr(3, &t), 0);
    CHECK_INT(g_req, TCGETS);
    CHECK(g_arg == &t);

    CHECK_INT(tcsetattr(3, TCSANOW, &t), 0);
    CHECK_INT(g_req, TCSETS);
    CHECK_INT(tcsetattr(3, TCSADRAIN, &t), 0);
    CHECK_INT(g_req, TCSETSW);
    CHECK_INT(tcsetattr(3, TCSAFLUSH, &t), 0);
    CHECK_INT(g_req, TCSETSF);
    CHECK(g_arg == &t);

    int calls = g_calls;
    errno = 0;
    CHECK_INT(tcsetattr(3, 9, &t), -1);
    CHECK_INT(errno, EINVAL);
    CHECK_INT(g_calls, calls);

    CHECK_INT(tcflush(3, TCIFLUSH), 0);
    CHECK_INT(g_req, TCFLSH);
    CHECK_INT((intptr_t)g_arg, TCIFLUSH);
    CHECK_INT(tcflush(3, TCIOFLUSH), 0);
    CHECK_INT((intptr_t)g_arg, TCIOFLUSH);

    CHECK_INT(tcdrain(3), 0);
    CHECK_INT(g_req, TCSBRK);
    CHECK_INT((intptr_t)g_arg, 1);

    g_ret = -1;
    CHECK_INT(tcgetattr(3, &t), -1);
    g_ret = 0;
}

int main(void)
{
    test_speed_table();
    test_framing();
    test_rates();
    test_refusals();
    test_from_line();
    test_cf_functions();
    test_cfmakeraw();
    test_dispatch();
    test_flush_and_break();
    test_no_wire_port();
    test_arg_pointers();
    test_libdune_wrappers();
    return t_report("test_termios");
}
