/*
 * The USB Serial/JTAG port as a terminal (ADR 087): the shipped jtag_port.c and tty_jtag.c over a
 * fake of ESP-IDF's driver. DuneOS never reads that port with a wait, and a reader deleted in a
 * wait leaves nothing taken for the next one.
 */
#include <errno.h>
#include <time.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>

#include "duneos/tty.h"
#include "duneos/platform.h"
#include "duneos/tty_jtag.h"
#include "tassert.h"

/* ---- the fake driver --------------------------------------------------------------- */

static struct {
    uint8_t         b[512];
    size_t          len;
    pthread_mutex_t m;
} g_drv = { .m = PTHREAD_MUTEX_INITIALIZER };
static unsigned g_calls, g_waiting_calls;
static bool     g_installed = true;

bool usb_serial_jtag_is_driver_installed(void) { return g_installed; }

/* ESP-IDF's blocking form would sleep here with the driver's lock taken. */
int usb_serial_jtag_read_bytes(void *buf, uint32_t length, uint32_t ticks)
{
    pthread_mutex_lock(&g_drv.m);
    g_calls++;
    if (ticks) g_waiting_calls++;
    size_t k = length < g_drv.len ? length : g_drv.len;
    memcpy(buf, g_drv.b, k);
    memmove(g_drv.b, g_drv.b + k, g_drv.len - k);
    g_drv.len -= k;
    pthread_mutex_unlock(&g_drv.m);
    return (int)k;
}

static void typed(const void *s, size_t n)
{
    pthread_mutex_lock(&g_drv.m);
    memcpy(g_drv.b + g_drv.len, s, n);
    g_drv.len += n;
    pthread_mutex_unlock(&g_drv.m);
}

/* ---- the fake supervisor ------------------------------------------------------------ */

static __thread int t_self;
static char g_tag[4];
static volatile int g_stop, g_interrupts;

static const void *h_self(void) { return &g_tag[t_self]; }
static duneos_child_role_t h_role(const void *owner)
{
    return owner == &g_tag[t_self] ? DUNEOS_CHILD_ROLE_OWNER : DUNEOS_CHILD_ROLE_FG;
}
static int h_interrupt(const void *o) { (void)o; g_interrupts++; return 1; }
static bool h_stop(void) { return g_stop != 0; }
static bool h_nb(int set) { (void)set; return false; }

static const duneos_tty_host_ops_t k_host = {
    .self = h_self, .role = h_role, .interrupt = h_interrupt, .stop_pending = h_stop,
    .stdin_nonblock = h_nb,
};
static volatile int g_bad_ptr;
bool duneos_supervisor_check_user_ptr(const void *p, size_t n) { (void)p; (void)n; return !g_bad_ptr; }
bool duneos_supervisor_check_app_writable_ptr(const void *p, size_t n) { (void)p; (void)n; return !g_bad_ptr; }

static duneos_tty_t g_tty = DUNEOS_TTY_INIT(&k_host);
duneos_tty_t *duneos_console_tty(void) { return &g_tty; }

/* ---- the cases ---------------------------------------------------------------------- */

static void test_claim_and_termios(void)
{
    struct termios t;
    CHECK_INT(duneos_tty_jtag_ioctl(TCGETS, &t), -ENXIO);        /* nobody owns it: ESP-IDF's file */
    CHECK_INT(duneos_tty_jtag_ioctl(TIOCSCTTY, NULL), 0);
    CHECK_INT(duneos_tty_jtag_ioctl(TCGETS, &t), 0);
    CHECK(t.c_cflag & CS8);
    t.c_lflag |= ISIG;
    t.c_cc[VINTR] = 3;
    CHECK_INT(duneos_tty_jtag_ioctl(TCSETS, &t), 0);
    struct termios u;
    CHECK_INT(duneos_tty_jtag_ioctl(TCGETS, &u), 0);
    CHECK(u.c_lflag & ISIG);
    t_self = 1;
    CHECK_INT(duneos_tty_jtag_ioctl(TIOCSCTTY, NULL), -EPERM);
    t_self = 0;
}

static void test_a_bad_pointer_is_a_fault(void)
{
    struct termios t;
    CHECK_INT(duneos_tty_jtag_ioctl(TIOCSCTTY, NULL), 0);
    g_bad_ptr = 1;
    CHECK_INT(duneos_tty_jtag_ioctl(TCGETS, &t), -EFAULT);
    CHECK_INT(duneos_tty_jtag_ioctl(TCSETS, &t), -EFAULT);
    g_bad_ptr = 0;
    CHECK_INT(duneos_tty_jtag_ioctl(TCGETS, &t), 0);
}

static void test_a_held_byte_keeps_its_place(void)
{
    char b[8];
    typed("abcdef", 6);
    CHECK_INT(duneos_tty_jtag_wait(20), 1);
    CHECK_INT(duneos_tty_jtag_read(b, sizeof(b)), 6);
    CHECK(memcmp(b, "abcdef", 6) == 0);
}

static void *long_wait(void *arg)
{
    int *rc = arg;
    *rc = duneos_tty_jtag_wait(300);
    return NULL;
}

static long ms_now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void test_a_sleeping_wait_holds_nothing_another_task_needs(void)
{
    int rc = -9;
    pthread_t th;
    pthread_create(&th, NULL, long_wait, &rc);
    usleep(40000);
    long t0 = ms_now();
    CHECK_INT(duneos_tty_jtag_wait(0), 0);
    CHECK(ms_now() - t0 < 60);
    typed("q", 1);
    pthread_join(th, NULL);
    CHECK_INT(rc, 1);
    char b[4];
    CHECK_INT(duneos_tty_jtag_read(b, sizeof(b)), 1);
}

static void test_two_waits_keep_the_first_byte(void)
{
    char b[8];
    typed("a", 1);
    CHECK_INT(duneos_tty_jtag_wait(20), 1);
    typed("b", 1);
    CHECK_INT(duneos_tty_jtag_wait(20), 1);
    CHECK_INT(duneos_tty_jtag_read(b, sizeof(b)), 2);
    CHECK(memcmp(b, "ab", 2) == 0);
}

static void test_bytes_in_the_terminal_queue_are_waited_for_and_flushed(void)
{
    char b[8];
    typed("xy", 2);
    CHECK_INT(duneos_tty_jtag_read(b, 1), 1);                  /* y stays in the terminal's queue */
    CHECK_INT(duneos_tty_jtag_wait(10), 1);
    CHECK_INT(duneos_tty_jtag_read(b, sizeof(b)), 1);
    CHECK_INT(b[0], 'y');

    typed("pq", 2);
    CHECK_INT(duneos_tty_jtag_read(b, 1), 1);
    CHECK_INT(duneos_tty_jtag_ioctl(TCFLSH, (void *)(intptr_t)TCIFLUSH), 0);
    CHECK_INT(duneos_tty_jtag_wait(10), 0);                    /* the queue was emptied too */
}

static void test_reads_never_wait_in_the_driver(void)
{
    char b[8];
    typed("ab", 2);
    CHECK_INT(duneos_tty_jtag_read(b, sizeof(b)), 2);
    CHECK(memcmp(b, "ab", 2) == 0);
    typed("\x03", 1);                         /* the owner at its prompt reads Ctrl-C as data */
    CHECK_INT(duneos_tty_jtag_read(b, sizeof(b)), 1);
    CHECK_INT(b[0], 3);
    CHECK_INT(duneos_tty_jtag_wait(20), 0);
    typed("z", 1);
    CHECK_INT(duneos_tty_jtag_wait(20), 1);
    CHECK_INT(duneos_tty_jtag_read(b, sizeof(b)), 1);
    CHECK_INT(b[0], 'z');
    g_stop = 1;
    CHECK_INT(duneos_tty_jtag_read(b, sizeof(b)), -EINTR);
    g_stop = 0;
    CHECK(g_calls > 0);
    CHECK_INT(g_waiting_calls, 0);            /* never a read that waits */
}

static void *blocked_reader(void *arg)
{
    (void)arg;
    char b[4];
    for (;;) (void)duneos_tty_jtag_read(b, sizeof(b));
    return NULL;
}

static void test_deleted_reader(void)
{
    for (int run = 0; run < 50; run++) {
        pthread_t th;
        pthread_create(&th, NULL, blocked_reader, NULL);
        usleep((useconds_t)(rand() % 4000));
        pthread_cancel(th);
        pthread_join(th, NULL);

        typed("k", 1);
        char c = 0;
        CHECK_INT(duneos_tty_jtag_read(&c, 1), 1);
        CHECK_INT(c, 'k');
    }
    CHECK_INT(g_waiting_calls, 0);
}

static void test_flush_and_release(void)
{
    typed("junk", 4);
    struct termios t;
    duneos_tty_jtag_ioctl(TCGETS, &t);
    CHECK_INT(duneos_tty_jtag_ioctl(TCFLSH, (void *)(intptr_t)TCIFLUSH), 0);
    char b[8];
    CHECK_INT(duneos_tty_jtag_wait(10), 0);
    (void)b;
    duneos_tty_release(&g_tty, &g_tag[0]);
    CHECK_INT(duneos_tty_jtag_read(b, sizeof(b)), -ENXIO);
    CHECK_INT(duneos_tty_jtag_wait(1), -ENXIO);
    CHECK_INT(duneos_tty_jtag_ioctl(TCGETS, &t), -ENXIO);
}

static void test_not_installed(void)
{
    g_installed = false;
    uint8_t c;
    CHECK_INT(duneos_platform_jtag_take(&c, 1), 0);
    g_installed = true;
}

int main(void)
{
    alarm(60);
    srand(11);
    test_claim_and_termios();
    test_a_bad_pointer_is_a_fault();
    test_a_held_byte_keeps_its_place();
    test_two_waits_keep_the_first_byte();
    test_a_sleeping_wait_holds_nothing_another_task_needs();
    test_bytes_in_the_terminal_queue_are_waited_for_and_flushed();
    test_reads_never_wait_in_the_driver();
    test_deleted_reader();
    test_flush_and_release();
    test_not_installed();
    return t_report("test_tty_jtag");
}
