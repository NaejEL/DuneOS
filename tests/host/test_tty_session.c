/*
 * The terminal of a shell (ADR 087), compiled from the shipped tty_session.c and tty_stdin.c over
 * the host OSAL, a fake serial port and a fake supervisor that keeps the real child table
 * (child_table.c): who gets Ctrl-C, who may read, what a stop does to a blocked read, and that
 * a reader deleted anywhere leaves the terminal usable.
 */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "duneos/tty.h"
#include "duneos/tty_stdin.h"
#include "tassert.h"

/* ---- allocator count --------------------------------------------------------------- */

static volatile unsigned g_allocs;
void *__real_malloc(size_t n);
void *__real_calloc(size_t a, size_t b);
void *__real_realloc(void *p, size_t n);
void *__wrap_malloc(size_t n)           { __atomic_add_fetch(&g_allocs, 1, __ATOMIC_RELAXED); return __real_malloc(n); }
void *__wrap_calloc(size_t a, size_t b) { __atomic_add_fetch(&g_allocs, 1, __ATOMIC_RELAXED); return __real_calloc(a, b); }
void *__wrap_realloc(void *p, size_t n) { __atomic_add_fetch(&g_allocs, 1, __ATOMIC_RELAXED); return __real_realloc(p, n); }

/* ---- the fake port ----------------------------------------------------------------- */

static struct {
    uint8_t         b[8192];
    size_t          head, len;
    pthread_mutex_t m;
} g_port = { .m = PTHREAD_MUTEX_INITIALIZER };

static void port_reset(void)
{
    pthread_mutex_lock(&g_port.m);
    g_port.head = g_port.len = 0;
    pthread_mutex_unlock(&g_port.m);
}

static void port_put(const void *s, size_t n)
{
    pthread_mutex_lock(&g_port.m);
    for (size_t i = 0; i < n; i++)
        g_port.b[(g_port.head + g_port.len++) % sizeof(g_port.b)] = ((const uint8_t *)s)[i];
    pthread_mutex_unlock(&g_port.m);
}

static size_t port_len(void)
{
    pthread_mutex_lock(&g_port.m);
    size_t n = g_port.len;
    pthread_mutex_unlock(&g_port.m);
    return n;
}

static int p_take(void *drv, void *buf, size_t n)
{
    (void)drv;
    pthread_mutex_lock(&g_port.m);
    size_t k = n < g_port.len ? n : g_port.len;
    for (size_t i = 0; i < k; i++) ((uint8_t *)buf)[i] = g_port.b[(g_port.head + i) % sizeof(g_port.b)];
    g_port.head = (g_port.head + k) % sizeof(g_port.b);
    g_port.len -= k;
    pthread_mutex_unlock(&g_port.m);
    return (int)k;
}

/* A wait is a sequence of 1 ms sleeps, where a reader can be deleted. */
static volatile int g_wait_lies, g_wait_calls;
static int p_wait(void *drv, uint32_t ms)
{
    (void)drv;
    g_wait_calls++;
    if (g_wait_lies) return 1;
    for (uint32_t i = 0; i < ms; i++) {
        if (port_len()) return 1;
        usleep(1000);
    }
    return port_len() != 0;
}

static int g_ioctl_cmd;
static int p_ioctl(void *drv, int cmd, void *arg)
{
    (void)drv; (void)arg;
    g_ioctl_cmd = cmd;
    return 0;
}

static int g_flushed;
static void p_flush(void *drv) { (void)drv; g_flushed++; }

static const duneos_tty_port_ops_t k_port = { p_take, p_wait, p_ioctl, p_flush };

/* ---- the fake supervisor ------------------------------------------------------------ */

#define NTASK 16

static char                 g_tag[NTASK];
static __thread int         t_self = 0;   /* index into g_tag; 0 is the shell */
static volatile int         g_stop[NTASK];
static volatile int         g_sigint[NTASK];
static duneos_child_table_t g_tbl;

#define TASK(i)  ((const void *)&g_tag[i])

static int idx_of(const void *p)
{
    return p ? (int)((const char *)p - g_tag) : -1;
}

static const void *slot_of(const void *task, void *ctx) { (void)ctx; return task; }

static const void *h_self(void) { return TASK(t_self); }

static duneos_child_role_t h_role(const void *owner)
{
    return duneos_child_role(&g_tbl, owner, TASK(t_self), slot_of, NULL);
}

static int h_interrupt(const void *owner)
{
    duneos_child_ref_t refs[DUNEOS_CHILD_MAX];
    int n = duneos_child_foreground(&g_tbl, owner, slot_of, NULL, refs);
    for (int i = 0; i < n; i++) {
        duneos_child_mark_stop_slot(&g_tbl, refs[i].slot, refs[i].gen, DUNEOS_CHILD_EXIT_INTR);
        g_sigint[idx_of(refs[i].slot)]++;
        g_stop[idx_of(refs[i].slot)] = 1;
    }
    return n;
}

static bool h_stop_pending(void) { return g_stop[t_self] != 0; }

static volatile int g_redirected;
static bool h_redirected(void) { return g_redirected != 0; }

static bool h_nonblock(int set)
{
    duneos_child_t *c = duneos_child_by_slot(&g_tbl, TASK(t_self), 1);
    if (!c) return false;
    if (set >= 0) c->nonblock0 = set != 0;
    return c->nonblock0;
}

static const duneos_tty_host_ops_t k_host = {
    .self = h_self, .role = h_role, .interrupt = h_interrupt,
    .stop_pending = h_stop_pending, .stdin_nonblock = h_nonblock, .stdin_redirected = h_redirected,
};

static duneos_tty_t g_tty = DUNEOS_TTY_INIT(&k_host);
duneos_tty_t *duneos_console_tty(void) { return &g_tty; }

static struct termios g_tio;

static void fresh(tcflag_t iflag, tcflag_t lflag)
{
    duneos_tty_release(&g_tty, TASK(0));
    duneos_child_table_init(&g_tbl);
    port_reset();
    memset((void *)g_stop, 0, sizeof(g_stop));
    memset((void *)g_sigint, 0, sizeof(g_sigint));
    memset(&g_tio, 0, sizeof(g_tio));
    g_tio.c_iflag = iflag;
    g_tio.c_lflag = lflag;
    g_tio.c_cc[VINTR] = 0x03;
    t_self = 0;
    CHECK_INT(duneos_tty_claim(&g_tty, &g_tio, &k_port, &g_tio), 0);
}

static void spawn(int parent, int slot, bool background)
{
    int err;
    duneos_child_t *c = duneos_child_reserve(&g_tbl, TASK(parent), &err);
    CHECK(c != NULL);
    if (!c) return;
    c->background = background;
    duneos_child_bind(c, TASK(slot), 1);
}

static long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

/* ---- Ctrl-C ----------------------------------------------------------------------- */

static void test_foreground_gets_sigint(void)
{
    fresh(ICRNL, ISIG);
    spawn(0, 1, false);                     /* a child that never reads */
    port_put("\x03", 1);
    CHECK_INT(duneos_tty_owner_wait(&g_tty), -EINTR);
    CHECK_INT(g_sigint[1], 1);
    CHECK_INT(duneos_tty_owner_wait(&g_tty), 0);   /* once per Ctrl-C */
    CHECK_INT(g_tbl.e[0].stop_code, DUNEOS_CHILD_EXIT_INTR);
}

static void test_reading_child_gets_it(void)
{
    fresh(ICRNL, ISIG);
    spawn(0, 1, false);
    t_self = 1;
    port_put("ab\x03", 3);
    char buf[8];
    CHECK_INT(duneos_tty_read_stdin(&g_tty, buf, sizeof(buf), false), -EINTR);
    CHECK_INT(g_sigint[1], 1);
    t_self = 0;
    CHECK_INT(duneos_tty_owner_wait(&g_tty), -EINTR);   /* the shell reports it too, once */
}

static void test_pipeline_and_grandchild(void)
{
    fresh(0, ISIG);
    for (int i = 1; i <= 4; i++) spawn(0, i, false);
    spawn(2, 5, false);                      /* a grandchild */
    spawn(5, 6, false);
    port_put("\x03", 1);
    CHECK_INT(duneos_tty_owner_wait(&g_tty), -EINTR);
    for (int i = 1; i <= 6; i++) CHECK_INT(g_sigint[i], 1);
}

static void test_job_is_left_alone(void)
{
    fresh(0, ISIG);
    spawn(0, 1, true);                       /* sleep 60 & */
    spawn(1, 2, false);                      /* what the job started */
    spawn(0, 3, false);                      /* the foreground command */
    port_put("\x03", 1);
    CHECK_INT(duneos_tty_owner_wait(&g_tty), -EINTR);
    CHECK_INT(g_sigint[1], 0);
    CHECK_INT(g_sigint[2], 0);
    CHECK_INT(g_sigint[3], 1);

    char buf[4];
    t_self = 1;
    CHECK_INT(duneos_tty_read_stdin(&g_tty, buf, sizeof(buf), false), -EIO);
    CHECK_INT(duneos_tty_read_dev(&g_tty, buf, sizeof(buf)), -EIO);
    t_self = 2;
    CHECK_INT(duneos_tty_read_stdin(&g_tty, buf, sizeof(buf), false), -EIO);
}

static void test_wait_with_only_a_job(void)
{
    fresh(0, ISIG);
    spawn(0, 1, true);
    port_put("\x03", 1);
    CHECK_INT(duneos_tty_owner_wait(&g_tty), -EINTR);   /* the `wait` built-in is interrupted */
    CHECK_INT(g_sigint[1], 0);                          /* and the job goes on */
    CHECK(g_tbl.e[0].state == DUNEOS_CHILD_RUNNING);
}

static void test_ctrl_c_before_the_child_runs(void)
{
    fresh(0, ISIG);
    port_put("\x03", 1);                 /* typed while the child was being loaded */
    spawn(0, 1, false);
    CHECK_INT(duneos_tty_owner_wait(&g_tty), -EINTR);
    CHECK_INT(g_sigint[1], 1);
}

static void test_owner_reads_ctrl_c_as_data(void)
{
    fresh(0, ISIG);
    spawn(0, 1, true);
    port_put("a\x03" "b", 3);
    char buf[8];
    int n = duneos_tty_read_dev(&g_tty, buf, sizeof(buf));
    CHECK_INT(n, 3);
    CHECK(buf[1] == 0x03);
    CHECK_INT(g_sigint[1], 0);
    CHECK_INT(duneos_tty_owner_wait(&g_tty), 0);
}

static void test_no_interrupt_with_isig_off(void)
{
    fresh(0, 0);
    spawn(0, 1, false);
    port_put("\x03", 1);
    CHECK_INT(duneos_tty_owner_wait(&g_tty), 0);
    CHECK_INT(port_len(), 1);               /* the line was not touched */
    CHECK_INT(g_sigint[1], 0);
}

static void test_typed_ahead_is_kept(void)
{
    fresh(ICRNL, ISIG);
    spawn(0, 1, false);
    port_put("echo ahead\r", 11);
    CHECK_INT(duneos_tty_owner_wait(&g_tty), 0);
    CHECK_INT(port_len(), 0);
    char buf[32];
    int n = duneos_tty_read_dev(&g_tty, buf, sizeof(buf));
    CHECK_INT(n, 11);
    CHECK(memcmp(buf, "echo ahead\n", 11) == 0);
}

/* ---- reads ------------------------------------------------------------------------- */

static void *stop_later(void *arg)
{
    usleep((useconds_t)(intptr_t)arg * 1000);
    g_stop[1] = 1;
    return NULL;
}

static long stopped_read_ms(void)
{
    fresh(0, 0);
    spawn(0, 1, false);
    t_self = 1;
    pthread_t th;
    pthread_create(&th, NULL, stop_later, (void *)(intptr_t)30);
    long t0 = now_ms();
    char buf[4];
    int rc = duneos_tty_read_stdin(&g_tty, buf, sizeof(buf), false);
    long took = now_ms() - t0;
    pthread_join(th, NULL);
    CHECK_INT(rc, -EINTR);
    CHECK(took >= 25);
    return took;
}

static void test_stop_ends_a_blocked_read(void)
{
    /* The best of ten: one try can lose the CPU to the rest of the PC. */
    long best = stopped_read_ms();
    for (int i = 1; i < 10 && best > 30 + DUNEOS_TTY_SLICE_MS + 20; i++) {
        long took = stopped_read_ms();
        if (took < best) best = took;
    }
    CHECK(best <= 30 + DUNEOS_TTY_SLICE_MS + 20);
}

static void test_a_stopped_read_leaves_what_was_typed_after(void)
{
    fresh(0, 0);
    spawn(0, 1, false);
    t_self = 1;
    g_stop[1] = 1;
    port_put("next", 4);
    char buf[8];
    CHECK_INT(duneos_tty_read_stdin(&g_tty, buf, sizeof(buf), false), -EINTR);
    CHECK_INT(duneos_tty_wait_stdin(&g_tty, 10), -EINTR);
    g_stop[1] = 0;
    t_self = 0;
    CHECK_INT(duneos_tty_read_dev(&g_tty, buf, sizeof(buf)), 4);
    CHECK(memcmp(buf, "next", 4) == 0);
}

static void test_a_redirected_stdin_is_not_the_terminals(void)
{
    fresh(0, ISIG);
    spawn(0, 1, false);
    t_self = 1;
    g_redirected = 1;
    int rc = -9, arg = 0;
    struct termios t;
    CHECK(!duneos_tty_stdin_fcntl(F_GETFL, 0, &rc));
    CHECK(!duneos_tty_stdin_fcntl(F_SETFL, O_NONBLOCK, &rc));
    CHECK(!duneos_tty_stdin_ioctl(TCGETS, &t, &rc));
    fd_set r;
    struct timeval tv = { 0, 1000 };
    FD_ZERO(&r); FD_SET(0, &r);
    CHECK(!duneos_tty_stdin_select(1, &r, NULL, NULL, &tv, &rc));
    g_redirected = 0;
    CHECK(duneos_tty_stdin_fcntl(F_GETFL, arg, &rc));
    FD_ZERO(&r); FD_SET(0, &r);
    CHECK(duneos_tty_stdin_select(1, &r, NULL, NULL, &tv, &rc));
    t_self = 0;
}

static void test_nonblock_and_data(void)
{
    fresh(0, 0);
    spawn(0, 1, false);
    t_self = 1;
    char buf[4];
    CHECK_INT(duneos_tty_read_stdin(&g_tty, buf, sizeof(buf), true), -EAGAIN);
    port_put("xyz", 3);
    CHECK_INT(duneos_tty_read_stdin(&g_tty, buf, 2, false), 2);
    CHECK_INT(duneos_tty_read_stdin(&g_tty, buf, 2, false), 1);
    CHECK(buf[0] == 'z');
}

static void test_every_byte_passes(void)
{
    fresh(0, 0);               /* ISIG off: rx and rb */
    spawn(0, 1, false);
    uint8_t all[1024], got[1024];
    for (int i = 0; i < 1024; i++) all[i] = (uint8_t)i;
    port_put(all, sizeof(all));
    t_self = 1;
    size_t n = 0;
    while (n < sizeof(got)) {
        int r = duneos_tty_read_stdin(&g_tty, got + n, sizeof(got) - n, false);
        CHECK(r > 0);
        if (r <= 0) break;
        n += (size_t)r;
    }
    CHECK(n == sizeof(got) && memcmp(got, all, sizeof(all)) == 0);

    port_put(all, 256);
    n = 0;
    t_self = 0;
    while (n < 256) {
        int r = duneos_tty_read_dev(&g_tty, got + n, 256 - n);
        CHECK(r >= 0);
        if (r == 0) break;
        n += (size_t)r;
    }
    CHECK(n == 256 && memcmp(got, all, 256) == 0);
}

static void test_no_owner_is_transparent(void)
{
    fresh(0, ISIG);
    duneos_tty_release(&g_tty, TASK(0));
    CHECK(!duneos_tty_owned(&g_tty, &g_tio));
    CHECK(!duneos_tty_dev_active(&g_tty, &g_tio));
    spawn(0, 1, false);
    t_self = 1;
    CHECK_INT(duneos_tty_stdin_route(&g_tty), DUNEOS_TTY_STDIN_PLAIN);
    ssize_t rc;
    CHECK(!duneos_tty_stdin_read(NULL, 0, &rc));
}

static void test_foreign_child_gets_end_of_file(void)
{
    fresh(0, ISIG);
    spawn(7, 8, false);                     /* a child of the telnet shell, task 7 */
    t_self = 8;
    CHECK_INT(duneos_tty_stdin_route(&g_tty), DUNEOS_TTY_STDIN_EOF);
    char buf[4];
    ssize_t rc = -5;
    CHECK(duneos_tty_stdin_read(buf, sizeof(buf), &rc));
    CHECK_INT(rc, 0);
    port_put("keep", 4);
    CHECK_INT(port_len(), 4);               /* the serial line was not touched */
}

static void test_a_background_child_of_a_foreground_one_is_a_job(void)
{
    fresh(0, ISIG);
    spawn(0, 1, false);                      /* a foreground command */
    spawn(1, 2, true);                       /* a job it started */
    port_put("\x03", 1);
    CHECK_INT(duneos_tty_owner_wait(&g_tty), -EINTR);
    CHECK_INT(g_sigint[1], 1);
    CHECK_INT(g_sigint[2], 0);
    char buf[4];
    t_self = 2;
    CHECK_INT(duneos_tty_read_stdin(&g_tty, buf, sizeof(buf), false), -EIO);
}

static void test_a_child_of_a_dead_shell_is_not_the_new_shells(void)
{
    fresh(0, ISIG);
    spawn(0, 1, false);
    duneos_child_gone_t gone[DUNEOS_CHILD_MAX];
    (void)duneos_child_parent_gone(&g_tbl, TASK(0), gone);     /* the shell dies, its slot is reused */
    port_put("\x03", 1);
    CHECK_INT(duneos_tty_owner_wait(&g_tty), -EINTR);
    CHECK_INT(g_sigint[1], 0);
    t_self = 1;
    CHECK_INT(duneos_tty_stdin_route(&g_tty), DUNEOS_TTY_STDIN_EOF);
}

static void test_a_foreign_child_selects_ready_at_once(void)
{
    fresh(0, ISIG);
    spawn(7, 8, false);
    t_self = 8;
    fd_set r;
    FD_ZERO(&r); FD_SET(0, &r);
    struct timeval tv = { 5, 0 };
    int rc = -9;
    CHECK(duneos_tty_stdin_select(1, &r, NULL, NULL, &tv, &rc));
    CHECK_INT(rc, 1);
    CHECK(FD_ISSET(0, &r));
    t_self = 0;
}

static void *put_k_later(void *arg)
{
    usleep((useconds_t)(intptr_t)arg * 1000);
    port_put("k", 1);
    return NULL;
}

static void test_select_timeouts_are_the_callers(void)
{
    fresh(0, ISIG);
    spawn(0, 1, false);
    t_self = 1;
    fd_set r;
    int rc = -9;

    FD_ZERO(&r); FD_SET(0, &r);
    pthread_t th;
    pthread_create(&th, NULL, stop_later, (void *)(intptr_t)40);
    long t0 = now_ms();
    CHECK(duneos_tty_stdin_select(1, &r, NULL, NULL, NULL, &rc));          /* no timeout: until a stop */
    long took = now_ms() - t0;
    pthread_join(th, NULL);
    CHECK_INT(rc, -1);
    CHECK_INT(errno, EINTR);
    CHECK(took >= 30);

    g_stop[1] = 0;
    FD_ZERO(&r); FD_SET(0, &r);
    struct timeval tv = { 1, 0 };                                           /* whole seconds count */
    pthread_create(&th, NULL, put_k_later, (void *)(intptr_t)150);
    t0 = now_ms();
    CHECK(duneos_tty_stdin_select(1, &r, NULL, NULL, &tv, &rc));
    took = now_ms() - t0;
    pthread_join(th, NULL);
    CHECK_INT(rc, 1);
    CHECK(took >= 100 && took < 900);
    t_self = 0;
}

static void test_claims(void)
{
    fresh(0, ISIG);
    t_self = 3;
    CHECK_INT(duneos_tty_claim(&g_tty, &g_tio, &k_port, &g_tio), -EPERM);
    t_self = 0;
    CHECK_INT(duneos_tty_claim(&g_tty, &g_tio, &k_port, &g_tio), 0);   /* again, by the owner */
    duneos_tty_release(&g_tty, TASK(3));                              /* not the owner: nothing */
    CHECK(duneos_tty_owned(&g_tty, &g_tio));
    duneos_tty_release(&g_tty, TASK(0));                              /* the owner was reaped */
    CHECK(!duneos_tty_owned(&g_tty, &g_tio));
    t_self = 3;
    CHECK_INT(duneos_tty_claim(&g_tty, &g_tio, &k_port, &g_tio), 0);
    duneos_tty_release(&g_tty, TASK(3));
}

/* ---- fd 0 -------------------------------------------------------------------------- */

static void test_nonblock_is_the_childs(void)
{
    fresh(0, ISIG);
    spawn(0, 1, false);
    spawn(0, 2, false);
    int rc = -9;
    t_self = 1;
    CHECK(duneos_tty_stdin_fcntl(F_SETFL, O_NONBLOCK, &rc));
    CHECK(duneos_tty_stdin_fcntl(F_GETFL, 0, &rc));
    CHECK(rc & O_NONBLOCK);
    char buf[2];
    ssize_t r;
    CHECK(duneos_tty_stdin_read(buf, sizeof(buf), &r));
    CHECK_INT(r, -1);
    CHECK_INT(errno, EAGAIN);

    t_self = 2;
    CHECK(duneos_tty_stdin_fcntl(F_GETFL, 0, &rc));
    CHECK(!(rc & O_NONBLOCK));
    t_self = 0;
    CHECK(!duneos_tty_stdin_fcntl(F_GETFL, 0, &rc));       /* the shell's own flags are the table's */

    /* it ends with the child: a new record in the same place starts blocking */
    duneos_child_abort(&g_tbl.e[0]);
    spawn(0, 1, false);
    t_self = 1;
    CHECK(duneos_tty_stdin_fcntl(F_GETFL, 0, &rc));
    CHECK(!(rc & O_NONBLOCK));
}

static void test_select_reports_the_terminal(void)
{
    fresh(0, ISIG);
    spawn(0, 1, false);
    t_self = 1;
    fd_set r;
    struct timeval tv = { 0, 0 };
    int rc = -9;

    FD_ZERO(&r); FD_SET(0, &r);
    CHECK(duneos_tty_stdin_select(1, &r, NULL, NULL, &tv, &rc));
    CHECK_INT(rc, 0);
    CHECK(!FD_ISSET(0, &r));

    port_put("x", 1);
    FD_ZERO(&r); FD_SET(0, &r);
    CHECK(duneos_tty_stdin_select(1, &r, NULL, NULL, &tv, &rc));
    CHECK_INT(rc, 1);
    CHECK(FD_ISSET(0, &r));

    FD_ZERO(&r); FD_SET(0, &r); FD_SET(4, &r);
    CHECK(!duneos_tty_stdin_select(5, &r, NULL, NULL, &tv, &rc));   /* a wider set is the table's */

    g_stop[1] = 1;
    while (port_len()) { char c; p_take(NULL, &c, 1); }
    duneos_tty_flush(&g_tty);
    FD_ZERO(&r); FD_SET(0, &r);
    tv.tv_usec = 50000;
    CHECK(duneos_tty_stdin_select(1, &r, NULL, NULL, &tv, &rc));
    CHECK_INT(rc, -1);
    CHECK_INT(errno, EINTR);

    g_stop[1] = 0;
    port_put("q", 1);
    FD_ZERO(&r); FD_SET(0, &r);
    CHECK(duneos_tty_stdin_select(1, &r, NULL, NULL, &tv, &rc));
    CHECK_INT(rc, 1);
    duneos_tty_flush(&g_tty);
    FD_ZERO(&r); FD_SET(0, &r);
    CHECK(duneos_tty_stdin_select(1, &r, NULL, NULL, &tv, &rc));
    CHECK_INT(rc, 0);                                       /* what was queued is gone */
}

static void test_ioctl_reaches_the_port(void)
{
    fresh(0, ISIG);
    spawn(0, 1, false);
    t_self = 1;
    int rc = -9;
    CHECK(duneos_tty_stdin_ioctl(TCGETS, &g_tio, &rc));
    CHECK_INT(g_ioctl_cmd, TCGETS);
    CHECK_INT(rc, 0);
    t_self = 0;
    CHECK(!duneos_tty_stdin_ioctl(TCGETS, &g_tio, &rc));
}

/* ---- deletion and allocation ------------------------------------------------------- */

static void *reader(void *arg)
{
    t_self = (int)(intptr_t)arg;
    char buf[8];
    for (;;) (void)duneos_tty_read_stdin(&g_tty, buf, sizeof(buf), false);
    return NULL;
}

static void *one_read(void *arg)
{
    t_self = (int)(intptr_t)arg;
    char buf[8];
    (void)duneos_tty_read_stdin(&g_tty, buf, sizeof(buf), false);
    return NULL;
}

static void test_a_release_leaves_no_reader_inside(void)
{
    for (int run = 0; run < 50; run++) {
        fresh(0, ISIG);
        spawn(0, 1, false);
        pthread_t th;
        pthread_create(&th, NULL, one_read, (void *)(intptr_t)1);
        usleep((useconds_t)(rand() % 4000));
        duneos_tty_release(&g_tty, TASK(0));
        pthread_join(th, NULL);
        CHECK(g_tty.port == NULL);
    }
}

static void test_deleted_reader(void)
{
    fresh(0, ISIG);
    spawn(0, 1, false);
    spawn(0, 2, false);
    for (int run = 0; run < 100; run++) {
        pthread_t th;
        pthread_create(&th, NULL, reader, (void *)(intptr_t)1);
        usleep((useconds_t)(rand() % 3000));
        pthread_cancel(th);
        pthread_join(th, NULL);

        port_put("k", 1);
        t_self = 2;
        char c = 0;
        int rc = duneos_tty_read_stdin(&g_tty, &c, 1, false);
        t_self = 0;
        CHECK_INT(rc, 1);
        CHECK_INT(c, 'k');
    }
    CHECK_INT(duneos_tty_owner_wait(&g_tty), 0);   /* the owner's lock is free too */
}

static void test_no_allocation(void)
{
    fresh(ICRNL, ISIG);
    spawn(0, 1, false);
    char c;
    unsigned before = g_allocs;
    for (int i = 0; i < 1000; i++) {
        port_put("a", 1);
        t_self = 0;
        CHECK_INT(duneos_tty_read_dev(&g_tty, &c, 1), 1);
        port_put("b", 1);
        t_self = 1;
        CHECK_INT(duneos_tty_read_stdin(&g_tty, &c, 1, false), 1);
        t_self = 0;
        CHECK_INT(duneos_tty_owner_wait(&g_tty), 0);
    }
    CHECK_INT(g_allocs - before, 0);
}

/* ---- the guards a second look found blind ------------------------------------------- */

static void test_owner_claims_again(void)
{
    int other;
    fresh(0, 0);
    port_put("ab", 2);
    char c = 0;
    CHECK_INT(duneos_tty_read_dev(&g_tty, &c, 1), 1);
    CHECK_INT(c, 'a');
    CHECK_INT(duneos_tty_claim(&g_tty, &g_tio, &k_port, &g_tio), 0);   /* the same task, the same line */
    CHECK_INT(duneos_tty_read_dev(&g_tty, &c, 1), 1);
    CHECK_INT(c, 'b');                                                  /* its queue is kept */
    CHECK_INT(duneos_tty_claim(&g_tty, &other, &k_port, &g_tio), -EPERM);   /* not another line */
}

static void test_the_wait_is_not_repeated(void)
{
    fresh(0, 0);
    char c;
    g_wait_lies = 1;
    g_wait_calls = 0;
    CHECK_INT(duneos_tty_read_dev(&g_tty, &c, 1), 0);
    CHECK_INT(g_wait_calls, 1);
    g_wait_lies = 0;
}

static void test_dev_active_follows_the_line(void)
{
    int other;
    fresh(0, 0);
    CHECK(!duneos_tty_dev_active(&g_tty, &g_tio));          /* nothing to do: the device reads as before */
    CHECK(!duneos_tty_owned(&g_tty, &other));               /* another device is not this terminal */
    CHECK(!duneos_tty_dev_active(&g_tty, &other));
    g_tio.c_iflag = ICRNL;
    CHECK(duneos_tty_dev_active(&g_tty, &g_tio));
    g_tio.c_iflag = 0;
    g_tio.c_lflag = ISIG;
    CHECK(duneos_tty_dev_active(&g_tty, &g_tio));
    g_tio.c_cc[VINTR] = 0;
    CHECK(!duneos_tty_dev_active(&g_tty, &g_tio));
    g_tio.c_cc[VINTR] = 3;
    g_tio.c_lflag = 0;
    port_put("q", 1);
    char c;
    CHECK_INT(duneos_tty_read_dev(&g_tty, &c, 1), 1);
    g_tio.c_lflag = ISIG;
    port_put("zz", 2);
    char two[2];
    spawn(0, 1, false);
    t_self = 1;
    CHECK_INT(duneos_tty_read_stdin(&g_tty, two, 1, false), 1);   /* one byte left in the queue */
    t_self = 0;
    g_tio.c_lflag = 0;
    CHECK(duneos_tty_dev_active(&g_tty, &g_tio));
}

static void *put_later(void *arg)
{
    usleep((useconds_t)(intptr_t)arg * 1000);
    port_put("x", 1);
    return NULL;
}

static void test_a_device_read_waits_one_slice(void)
{
    fresh(0, 0);
    char c;
    long t0 = now_ms();
    CHECK_INT(duneos_tty_read_dev(&g_tty, &c, 1), 0);       /* idle: 0 after 100 ms, as the UART always did */
    long took = now_ms() - t0;
    CHECK(took >= DUNEOS_TTY_SLICE_MS - 10 && took <= DUNEOS_TTY_SLICE_MS + 60);

    pthread_t th;
    pthread_create(&th, NULL, put_later, (void *)(intptr_t)30);
    t0 = now_ms();
    CHECK_INT(duneos_tty_read_dev(&g_tty, &c, 1), 1);       /* a byte arriving during the wait is returned */
    took = now_ms() - t0;
    pthread_join(th, NULL);
    CHECK(took < DUNEOS_TTY_SLICE_MS);
}

static void test_a_foreground_device_read_still_stops(void)
{
    fresh(0, ISIG);
    spawn(0, 1, false);
    t_self = 1;
    port_put("\x03", 1);
    char c;
    CHECK_INT(duneos_tty_read_dev(&g_tty, &c, 1), 0);
    CHECK_INT(g_sigint[1], 1);
}

static void test_a_job_cannot_wait_on_the_line(void)
{
    fresh(0, ISIG);
    spawn(0, 1, true);
    t_self = 1;
    CHECK_INT(duneos_tty_wait_stdin(&g_tty, 0), -EIO);
}

static void test_an_old_interrupt_does_not_reach_the_next_command(void)
{
    fresh(0, ISIG);
    spawn(0, 1, false);
    t_self = 1;
    port_put("\x03", 1);
    char c;
    CHECK_INT(duneos_tty_read_stdin(&g_tty, &c, 1, false), -EINTR);   /* the child reads it; the shell never waited */
    duneos_child_abort(&g_tbl.e[0]);
    t_self = 0;
    char line[4];
    port_put("a", 1);
    CHECK_INT(duneos_tty_read_dev(&g_tty, line, sizeof(line)), 1);    /* the prompt reads again */
    spawn(0, 2, false);
    CHECK_INT(duneos_tty_owner_wait(&g_tty), 0);
}

static void test_one_look_is_bounded(void)
{
    fresh(0, ISIG);
    spawn(0, 1, false);
    uint8_t b[1000];
    memset(b, 'a', sizeof(b));
    port_put(b, sizeof(b));
    CHECK_INT(duneos_tty_owner_wait(&g_tty), 0);
    CHECK(port_len() > 0 && port_len() < sizeof(b));       /* the lock is never held for the whole backlog */
}

static void test_only_the_owner_waits_on_the_terminal(void)
{
    fresh(0, ISIG);
    spawn(0, 1, false);
    t_self = 1;
    port_put("\x03", 1);
    CHECK_INT(duneos_tty_owner_wait(&g_tty), 0);
    CHECK_INT(port_len(), 1);
    CHECK_INT(g_sigint[1], 0);
}

static void test_a_full_queue_does_not_lose_or_hide_bytes(void)
{
    fresh(0, 0);
    uint8_t in[600];
    for (int i = 0; i < 600; i++) in[i] = (uint8_t)('a' + i % 23);
    port_put(in, sizeof(in));
    for (int i = 0; i < 600; i++) {
        char c = 0;
        CHECK_INT(duneos_tty_read_dev(&g_tty, &c, 1), 1);       /* the line's own flow control */
        if (c != (char)in[i]) { CHECK_INT(c, in[i]); break; }
    }

    fresh(0, ISIG);
    spawn(0, 1, false);
    t_self = 1;
    uint8_t full[256];
    memset(full, 'a', sizeof(full));
    port_put(full, sizeof(full));
    CHECK_INT(duneos_tty_wait_stdin(&g_tty, 0), 1);             /* the queue is full */
    port_put("\x03", 1);
    CHECK_INT(duneos_tty_wait_stdin(&g_tty, 0), -EINTR);
    CHECK_INT(g_sigint[1], 1);                                  /* and Ctrl-C is not hidden behind it */
}

/* Six foreground readers at once: every byte comes out once. */
static volatile int g_producing;
static unsigned g_count[256];
static pthread_mutex_t g_count_m = PTHREAD_MUTEX_INITIALIZER;

static void *racer(void *arg)
{
    t_self = (int)(intptr_t)arg;
    char buf[7];
    while (g_producing || port_len()) {
        int n = duneos_tty_read_stdin(&g_tty, buf, sizeof(buf), true);
        if (n > 0) {
            pthread_mutex_lock(&g_count_m);
            for (int i = 0; i < n; i++) g_count[(uint8_t)buf[i]]++;
            pthread_mutex_unlock(&g_count_m);
        }
    }
    return NULL;
}

#define RACERS 6

static void test_readers_never_share_a_byte(void)
{
    fresh(0, 0);
    for (int i = 1; i <= RACERS; i++) spawn(0, i, false);
    memset(g_count, 0, sizeof(g_count));
    g_producing = 1;
    pthread_t th[RACERS];
    for (int i = 0; i < RACERS; i++) pthread_create(&th[i], NULL, racer, (void *)(intptr_t)(i + 1));
    unsigned sent[256] = { 0 };
    for (int round = 0; round < 20000; round++) {
        uint8_t b[16];
        for (int i = 0; i < 16; i++) { b[i] = (uint8_t)('a' + (round + i) % 26); sent[b[i]]++; }
        while (port_len() > 2000) sched_yield();
        port_put(b, sizeof(b));
    }
    g_producing = 0;
    for (int i = 0; i < RACERS; i++) pthread_join(th[i], NULL);
    for (;;) {                                                   /* what the readers left in the queue */
        char buf[64];
        t_self = 1;
        int n = duneos_tty_read_stdin(&g_tty, buf, sizeof(buf), true);
        t_self = 0;
        if (n <= 0) break;
        for (int i = 0; i < n; i++) g_count[(uint8_t)buf[i]]++;
    }
    for (int c = 'a'; c <= 'z'; c++) {
        CHECK_INT(g_count[c], sent[c]);
        if (g_count[c] != sent[c]) break;
    }
}

int main(void)
{
    alarm(60);
    srand(7);
    test_foreground_gets_sigint();
    test_reading_child_gets_it();
    test_pipeline_and_grandchild();
    test_job_is_left_alone();
    test_wait_with_only_a_job();
    test_ctrl_c_before_the_child_runs();
    test_owner_reads_ctrl_c_as_data();
    test_no_interrupt_with_isig_off();
    test_typed_ahead_is_kept();
    test_stop_ends_a_blocked_read();
    test_a_stopped_read_leaves_what_was_typed_after();
    test_nonblock_and_data();
    test_a_redirected_stdin_is_not_the_terminals();
    test_every_byte_passes();
    test_no_owner_is_transparent();
    test_foreign_child_gets_end_of_file();
    test_a_background_child_of_a_foreground_one_is_a_job();
    test_a_child_of_a_dead_shell_is_not_the_new_shells();
    test_a_foreign_child_selects_ready_at_once();
    test_select_timeouts_are_the_callers();
    test_claims();
    test_nonblock_is_the_childs();
    test_select_reports_the_terminal();
    test_ioctl_reaches_the_port();
    test_deleted_reader();
    test_a_release_leaves_no_reader_inside();
    test_no_allocation();
    test_dev_active_follows_the_line();
    test_a_device_read_waits_one_slice();
    test_a_foreground_device_read_still_stops();
    test_a_job_cannot_wait_on_the_line();
    test_an_old_interrupt_does_not_reach_the_next_command();
    test_one_look_is_bounded();
    test_only_the_owner_waits_on_the_terminal();
    test_owner_claims_again();
    test_the_wait_is_not_repeated();
    test_a_full_queue_does_not_lose_or_hide_bytes();
    test_readers_never_share_a_byte();
    return t_report("test_tty_session");
}
