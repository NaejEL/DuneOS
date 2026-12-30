/*
 * test_vfs_devfs.c — VFS-NATIVE-01 S2: the SHIPPED vfs_dev.c (the file is
 * #included) mounted on the real native dispatch, with fake drivers.
 *
 * Covers the open/read/write path of a native fd, errno translation of a
 * driver's two failure conventions, select()/poll() waits on devfs fds through
 * the native wait queues (task notify, ISR notify, a timeout that is never
 * early, a stop-wake, a deleted task's reaped waiter, a dup'd fd), the refusal
 * of a set mixing devfs with a passthrough fd, and that no wait allocates.
 *
 * DEVREAD-01: a blocking read() of a driver with a readiness callback waits on
 * the same queues: data wakes it, a stop-wake ends it with -EINTR and no data,
 * a stop made before the wait is seen, a non-blocking fd never waits, and 1000
 * blocked reads allocate nothing.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#include "../../kernel/duneos_kernel/src/vfs_dev.c"
#include "tassert.h"

/* tests/host/Makefile links this suite with --wrap on the allocator. */
static unsigned long heap_calls;
void *__real_malloc(size_t n);
void *__real_calloc(size_t n, size_t m);
void *__real_realloc(void *p, size_t n);
void *__wrap_malloc(size_t n)           { heap_calls++; return __real_malloc(n); }
void *__wrap_calloc(size_t n, size_t m) { heap_calls++; return __real_calloc(n, m); }
void *__wrap_realloc(void *p, size_t n) { heap_calls++; return __real_realloc(p, n); }

void klog_write(char level, const char *tag, const char *fmt, ...)
{
    (void)level; (void)tag; (void)fmt;
}

/* The supervisor's answer for the tasks of this suite: pending for one task. */
static volatile osal_task_t g_stop_task;

bool duneos_supervisor_stop_pending(void)
{
    return g_stop_task && g_stop_task == osal_task_current();
}

static duneos_vfs_t g_v;

duneos_vfs_t *duneos_vfs_get(void) { return &g_v; }

int duneos_vfs_mount_native(const char *path, const duneos_vfs_backend_t *be, void *ctx)
{
    return duneos_vfs_mount(&g_v.mounts, path, be, ctx);
}

/* /sys and /proc are mounted by vfs/vfs_pseudo.c, which this suite does not link. */
int duneos_vfs_mount_pseudofs(void) { return 0; }

#define NOTIFY_DELAY_US 30000
#define WAIT_SLICE_MS   2000
#define WAITS_COUNTED   1000

/* ---- fake drivers --------------------------------------------------------- */

static volatile int g_avail;
static unsigned g_poll_us;      /* how long the driver takes to answer */
static volatile int g_sec_depth;
static volatile int g_read_depth = -1;

static void sec_enter(void) { __atomic_add_fetch(&g_sec_depth, 1, __ATOMIC_SEQ_CST); }
static void sec_leave(void) { __atomic_sub_fetch(&g_sec_depth, 1, __ATOMIC_SEQ_CST); }

static bool evt_readable(duneos_devfd_t *fd)
{
    (void)fd;
    if (g_poll_us) usleep(g_poll_us);
    return g_avail > 0;
}

static ssize_t evt_read(duneos_devfd_t *fd, void *buf, size_t len)
{
    (void)fd;
    g_read_depth = g_sec_depth;
    if (g_avail <= 0 || len == 0) {
        errno = EAGAIN;
        return -1;
    }
    g_avail--;
    ((char *)buf)[0] = 'k';
    return 1;
}

static ssize_t sink_write(duneos_devfd_t *fd, const void *buf, size_t len)
{
    (void)fd; (void)buf;
    return (ssize_t)len;
}

static volatile int g_write_depth = -1;

static ssize_t pipe_write(duneos_devfd_t *fd, const void *buf, size_t len)
{
    (void)fd; (void)buf;
    g_write_depth = g_sec_depth;
    return (ssize_t)len;
}

static volatile int g_plain_depth = -1;
static volatile int g_peer_depth = -1;

static ssize_t plain_read(duneos_devfd_t *fd, void *buf, size_t len)
{
    (void)fd; (void)buf; (void)len;
    g_plain_depth = g_sec_depth;
    return 0;
}

static ssize_t peer_read(duneos_devfd_t *fd, void *buf, size_t len)
{
    (void)fd; (void)buf; (void)len;
    g_peer_depth = g_sec_depth;
    return 0;
}

static ssize_t sink_read(duneos_devfd_t *fd, void *buf, size_t len)
{
    (void)fd; (void)buf; (void)len;
    errno = EIO;
    return -1;
}

static ssize_t raw_read(duneos_devfd_t *fd, void *buf, size_t len)
{
    (void)fd; (void)buf; (void)len;
    return -ENODATA;
}

static int raw_ioctl(duneos_devfd_t *fd, int cmd, void *arg)
{
    (void)fd; (void)cmd;
    *(int *)arg = 9;
    return -EINVAL;
}

static int refuse_open(duneos_devfd_t *fd, int flags)
{
    (void)fd; (void)flags;
    errno = EBUSY;
    return -1;
}

static const duneos_dev_driver_t drv_evt  = { .name = "evt", .read = evt_read,
                                              .readable = evt_readable };
static const duneos_dev_driver_t drv_sink = { .name = "sink", .read = sink_read,
                                              .write = sink_write };
static const duneos_dev_driver_t drv_pipe = { .name = "pipe", .write = pipe_write,
                                              .write_waits = true };
static const duneos_dev_driver_t drv_plain = { .name = "plain", .read = plain_read };
static const duneos_dev_driver_t drv_peer  = { .name = "peer", .read = peer_read,
                                               .read_waits = true };
static const duneos_dev_driver_t drv_raw  = { .name = "raw", .read = raw_read,
                                              .ioctl = raw_ioctl };
static const duneos_dev_driver_t drv_busy = { .name = "busy", .open = refuse_open };

/* ---- a passthrough-like backend: no `poll` -------------------------------- */

static int pass_selects;

static int pass_open(void *ctx, const char *path, int flags, int mode)
{
    (void)ctx; (void)path; (void)flags; (void)mode;
    return 5;
}

static int pass_close(void *ctx, int handle)
{
    (void)ctx; (void)handle;
    return 0;
}

static int pass_select(void *ctx, int nfds, fd_set *r, fd_set *w, fd_set *e,
                       struct timeval *tv)
{
    (void)ctx; (void)nfds; (void)tv;
    pass_selects++;
    if (r) FD_ZERO(r);
    if (w) FD_ZERO(w);
    if (e) FD_ZERO(e);
    return 0;
}

static const duneos_vfs_backend_t pass_be = { .name = "pass", .open = pass_open,
                                              .close = pass_close, .select = pass_select };

/* ---- helpers --------------------------------------------------------------- */

static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}

static int open_dev(const char *name)
{
    char path[32];
    snprintf(path, sizeof path, "/dev/%s", name);
    return duneos_vfs_open(&g_v, path, O_RDWR, 0);
}

static int select_read(int fd, uint32_t ms)
{
    fd_set r;
    FD_ZERO(&r);
    FD_SET(fd, &r);
    struct timeval tv = { .tv_sec = ms / 1000, .tv_usec = (ms % 1000) * 1000 };
    int n = duneos_vfs_select(&g_v, fd + 1, &r, NULL, NULL, ms == UINT32_MAX ? NULL : &tv);
    if (n > 0) CHECK(FD_ISSET(fd, &r));
    return n;
}

typedef struct {
    bool        isr;
    int         avail;
    const void *stop_owner;
} poke_t;

static void *poke(void *raw)
{
    poke_t *p = raw;
    usleep(NOTIFY_DELAY_US);
    if (p->stop_owner) {
        duneos_vfs_wake_task(&g_v, p->stop_owner);
        return NULL;
    }
    g_avail = p->avail;
    if (p->isr) duneos_dev_select_notify_isr(&drv_evt, NULL);
    else        duneos_dev_select_notify(&drv_evt);
    return NULL;
}

static void drain_evt(int fd)
{
    char c;
    while (g_avail > 0) CHECK_INT(duneos_vfs_read(&g_v, fd, &c, 1), 1);
}

/* ---- the call path ---------------------------------------------------------- */

static void test_a_device_opens_reads_and_writes_as_a_native_fd(void)
{
    int fd = open_dev("sink");
    CHECK(fd >= 0);
    CHECK_INT(duneos_vfs_write(&g_v, fd, "abc", 3), 3);
    char b[4];
    CHECK_INT(duneos_vfs_read(&g_v, fd, b, sizeof b), -EIO);
    CHECK_INT(duneos_vfs_lseek(&g_v, fd, 0, SEEK_SET), -ESPIPE);
    int arg = 0;
    CHECK_INT(duneos_vfs_ioctl(&g_v, fd, 1, &arg), -ENOTTY);
    struct stat st;
    CHECK_INT(duneos_vfs_fstat(&g_v, fd, &st), 0);
    CHECK(S_ISCHR(st.st_mode));
    CHECK_INT(duneos_vfs_close(&g_v, fd), 0);
    CHECK_INT(duneos_vfs_write(&g_v, fd, "x", 1), -EBADF);
}

static void test_both_failure_conventions_become_minus_errno(void)
{
    int fd = open_dev("raw");
    char b[2];
    CHECK_INT(duneos_vfs_read(&g_v, fd, b, sizeof b), -ENODATA);
    int arg = 0;
    CHECK_INT(duneos_vfs_ioctl(&g_v, fd, 1, &arg), -EINVAL);
    CHECK_INT(arg, 9);
    duneos_vfs_close(&g_v, fd);

    CHECK_INT(open_dev("busy"), -EBUSY);
    CHECK_INT(open_dev("nothing"), -ENOENT);
    CHECK_INT(duneos_vfs_fd_count(&g_v.fds), 0);
}

static void test_the_mount_root_and_the_nodes_stat_and_list(void)
{
    struct stat st;
    CHECK_INT(duneos_vfs_stat(&g_v, "/dev", &st), 0);
    CHECK(S_ISDIR(st.st_mode));
    CHECK_INT(duneos_vfs_stat(&g_v, "/dev/evt", &st), 0);
    CHECK(S_ISCHR(st.st_mode));
    CHECK_INT(duneos_vfs_stat(&g_v, "/dev/zzz", &st), -ENOENT);

    void *d;
    CHECK_INT(duneos_vfs_opendir(&g_v, "/dev", &d), 0);
    int n = 0;
    struct dirent *e;
    while ((e = duneos_vfs_readdir(&g_v, d)) != NULL) {
        CHECK_INT(e->d_type, DT_CHR);
        n++;
    }
    CHECK_INT(n, s_driver_count);
    CHECK_INT(duneos_vfs_closedir(&g_v, d), 0);
}

/* ---- waits ------------------------------------------------------------------- */

static void test_a_readable_device_returns_at_once_without_a_waiter(void)
{
    int fd = open_dev("evt");
    g_avail = 1;
    CHECK_INT(select_read(fd, WAIT_SLICE_MS), 1);
    CHECK_INT(duneos_vfs_wait_active(&g_v.waits), 0);
    drain_evt(fd);
    duneos_vfs_close(&g_v, fd);
}

static void test_a_task_notify_wakes_a_select(void)
{
    int fd = open_dev("evt");
    g_avail = 0;
    poke_t p = { .avail = 1 };
    pthread_t th;
    CHECK_INT(pthread_create(&th, NULL, poke, &p), 0);
    CHECK_INT(select_read(fd, WAIT_SLICE_MS), 1);
    pthread_join(th, NULL);
    CHECK_INT(duneos_vfs_wait_active(&g_v.waits), 0);
    drain_evt(fd);
    duneos_vfs_close(&g_v, fd);
}

static void test_an_isr_notify_wakes_a_select(void)
{
    int fd = open_dev("evt");
    g_avail = 0;
    poke_t p = { .avail = 1, .isr = true };
    pthread_t th;
    CHECK_INT(pthread_create(&th, NULL, poke, &p), 0);
    CHECK_INT(select_read(fd, WAIT_SLICE_MS), 1);
    pthread_join(th, NULL);
    drain_evt(fd);
    duneos_vfs_close(&g_v, fd);
}

static void test_a_notify_for_another_driver_wakes_nothing(void)
{
    int fd = open_dev("evt");
    int other = open_dev("sink");
    g_avail = 0;
    duneos_dev_select_notify(&drv_sink);
    CHECK_INT(select_read(fd, 25), 0);
    duneos_vfs_close(&g_v, other);
    duneos_vfs_close(&g_v, fd);
}

static void test_a_timeout_is_never_early(void)
{
    int fd = open_dev("evt");
    g_avail = 0;
    static const uint32_t ms[] = { 1, 9, 40 };
    for (unsigned i = 0; i < sizeof(ms) / sizeof(ms[0]); i++) {
        uint64_t t0 = now_ns();
        CHECK_INT(select_read(fd, ms[i]), 0);
        CHECK(now_ns() - t0 >= (uint64_t)ms[i] * 1000000u);
    }
    /* A new millisecond of the clock, which counts whole ones, begins while the driver is asked. */
    while (now_ns() % 1000000u < 900000u) { }
    uint64_t t0 = now_ns();
    g_poll_us = 200;
    CHECK_INT(select_read(fd, 1), 0);
    g_poll_us = 0;
    CHECK(now_ns() - t0 >= 1000000u);
    CHECK_INT(select_read(fd, 0), 0);
    CHECK_INT(duneos_vfs_wait_active(&g_v.waits), 0);
    duneos_vfs_close(&g_v, fd);
}

static void test_a_dupd_fd_is_notified_too(void)
{
    int fd = open_dev("evt");
    int fd2 = duneos_vfs_fcntl(&g_v, fd, F_DUPFD, 0);
    CHECK(fd2 > fd);
    g_avail = 0;
    poke_t p = { .avail = 1 };
    pthread_t th;
    CHECK_INT(pthread_create(&th, NULL, poke, &p), 0);
    CHECK_INT(select_read(fd2, WAIT_SLICE_MS), 1);
    pthread_join(th, NULL);
    drain_evt(fd);
    duneos_vfs_close(&g_v, fd2);
    duneos_vfs_close(&g_v, fd);
}

static void test_write_is_ready_for_a_writer_and_not_for_a_reader_only_device(void)
{
    int sink = open_dev("sink");
    int evt  = open_dev("evt");
    fd_set w;
    struct timeval tv = { 0, 20000 };

    FD_ZERO(&w);
    FD_SET(sink, &w);
    CHECK_INT(duneos_vfs_select(&g_v, sink + 1, NULL, &w, NULL, &tv), 1);
    CHECK(FD_ISSET(sink, &w));

    FD_ZERO(&w);
    FD_SET(evt, &w);
    CHECK_INT(duneos_vfs_select(&g_v, evt + 1, NULL, &w, NULL, &tv), 0);
    CHECK(!FD_ISSET(evt, &w));

    duneos_vfs_close(&g_v, evt);
    duneos_vfs_close(&g_v, sink);
}

static void test_a_set_of_readers_and_writers_reports_each_bit(void)
{
    int sink = open_dev("sink");
    int evt  = open_dev("evt");
    g_avail = 1;
    fd_set r, w;
    FD_ZERO(&r); FD_ZERO(&w);
    FD_SET(evt, &r);
    FD_SET(sink, &r);          /* always readable: no readiness callback */
    FD_SET(sink, &w);
    int nfds = (evt > sink ? evt : sink) + 1;
    CHECK_INT(duneos_vfs_select(&g_v, nfds, &r, &w, NULL, NULL), 3);
    CHECK(FD_ISSET(evt, &r) && FD_ISSET(sink, &r) && FD_ISSET(sink, &w));
    drain_evt(evt);
    duneos_vfs_close(&g_v, evt);
    duneos_vfs_close(&g_v, sink);
}

/* A task that has finished its work is deleted; deleting one that is still
 * blocked in an OSAL wait would stop it instead of waiting for its result. */
static void end_task(osal_task_t h, volatile bool *done)
{
    for (int i = 0; i < 5000 && !*done; i++) usleep(1000);
    CHECK(*done);
    osal_task_delete(h);
}

typedef struct {
    int         fd;
    osal_task_t task;
    int         rc;
    uint32_t    ms;
    volatile bool done;
} waiter_t;

static void waiter_main(void *raw)
{
    waiter_t *w = raw;
    w->task = osal_task_current();
    w->rc = select_read(w->fd, w->ms);
    w->done = true;
}

static osal_task_t start_waiter(waiter_t *w)
{
    osal_task_t h;
    osal_task_config_t cfg = { .name = "waiter", .func = waiter_main, .arg = w };
    CHECK_INT(osal_task_create(&cfg, &h), 0);
    return h;
}

static void wait_for_waiters(int n)
{
    for (int i = 0; i < 500 && duneos_vfs_wait_active(&g_v.waits) != n; i++) usleep(2000);
    CHECK_INT(duneos_vfs_wait_active(&g_v.waits), n);
}

static void test_a_stop_wake_ends_a_devfs_wait_with_eintr(void)
{
    int fd = open_dev("evt");
    g_avail = 0;
    waiter_t w = { .fd = fd, .ms = UINT32_MAX };
    osal_task_t h = start_waiter(&w);
    wait_for_waiters(1);

    CHECK_INT(duneos_vfs_wake_task(&g_v, w.task), 1);
    end_task(h, &w.done);
    CHECK_INT(w.rc, -EINTR);
    CHECK_INT(duneos_vfs_wait_active(&g_v.waits), 0);
    duneos_vfs_close(&g_v, fd);
}

static void test_a_stop_wake_only_touches_its_own_task(void)
{
    int fd = open_dev("evt");
    g_avail = 0;
    waiter_t w = { .fd = fd, .ms = 120 };
    osal_task_t h = start_waiter(&w);
    wait_for_waiters(1);

    int other;
    CHECK_INT(duneos_vfs_wake_task(&g_v, &other), 0);
    end_task(h, &w.done);
    CHECK_INT(w.rc, 0);
    duneos_vfs_close(&g_v, fd);
}

static void test_a_reaped_waiter_is_never_notified(void)
{
    int fd = open_dev("evt");
    g_avail = 0;
    waiter_t w = { .fd = fd, .ms = 200 };
    osal_task_t h = start_waiter(&w);
    wait_for_waiters(1);

    CHECK_INT(duneos_vfs_reap_task(&g_v, w.task), 1);
    CHECK_INT(duneos_vfs_wait_active(&g_v.waits), 0);
    CHECK_INT(duneos_vfs_notify(&g_v, &s_devfs_backend, notify_match, (void *)&drv_evt,
                                DUNEOS_VFS_WAIT_READ), 0);
    end_task(h, &w.done);
    duneos_vfs_close(&g_v, fd);
}

static void test_a_full_waiter_table_is_enomem_not_a_spin(void)
{
    int fd = open_dev("evt");
    g_avail = 0;
    duneos_vfs_wait_set_t watch = { 0 };
    int idx[DUNEOS_VFS_WAIT_MAX];
    for (int i = 0; i < DUNEOS_VFS_WAIT_MAX; i++) {
        idx[i] = duneos_vfs_wait_begin(&g_v.waits, &watch, &watch);
        CHECK(idx[i] >= 0);
    }
    CHECK_INT(select_read(fd, 50), -ENOMEM);
    CHECK_INT(select_read(fd, 0), 0);   /* a poll needs no waiter */
    g_avail = 1;                        /* nothing to sleep on, but ready is an answer */
    CHECK_INT(select_read(fd, 50), 1);
    drain_evt(fd);
    for (int i = 0; i < DUNEOS_VFS_WAIT_MAX; i++) duneos_vfs_wait_end(&g_v.waits, idx[i]);
    duneos_vfs_close(&g_v, fd);
}

/* ---- mixed sets ---------------------------------------------------------------- */

static void test_a_set_mixing_devfs_and_a_passthrough_fd_is_refused(void)
{
    CHECK_INT(duneos_vfs_mount(&g_v.mounts, "/", &pass_be, NULL), 0);
    int dev = open_dev("evt");
    int file = duneos_vfs_open(&g_v, "/etc/x", O_RDONLY, 0);
    CHECK(file >= 0);

    fd_set r;
    FD_ZERO(&r);
    FD_SET(dev, &r);
    FD_SET(file, &r);
    int nfds = (dev > file ? dev : file) + 1;
    struct timeval tv = { 0, 1000 };
    CHECK_INT(duneos_vfs_select(&g_v, nfds, &r, NULL, NULL, &tv), -EINVAL);
    CHECK_INT(pass_selects, 0);

    FD_ZERO(&r);
    FD_SET(file, &r);
    CHECK_INT(duneos_vfs_select(&g_v, file + 1, &r, NULL, NULL, &tv), 0);
    CHECK_INT(pass_selects, 1);

    FD_ZERO(&r);
    FD_SET(63, &r);
    CHECK_INT(duneos_vfs_select(&g_v, 64, &r, NULL, NULL, &tv), -EBADF);

    duneos_vfs_close(&g_v, file);
    duneos_vfs_close(&g_v, dev);
    CHECK_INT(duneos_vfs_unmount(&g_v.mounts, "/"), 0);
}

/* ---- no heap ------------------------------------------------------------------- */

static volatile int  g_go;
static volatile bool g_poker_quit;

static void *poker(void *unused)
{
    (void)unused;
    unsigned n = 0;
    while (!g_poker_quit) {
        if (!g_go) {
            usleep(100);
            continue;
        }
        usleep(150);   /* let the waiter block */
        g_avail = 1;
        if (n++ % 2) duneos_dev_select_notify_isr(&drv_evt, NULL);
        else         duneos_dev_select_notify(&drv_evt);
        g_go = 0;
    }
    return NULL;
}

static void test_a_wait_allocates_nothing(void)
{
    int fd = open_dev("evt");
    pthread_t th;
    CHECK_INT(pthread_create(&th, NULL, poker, NULL), 0);

    unsigned long before = heap_calls;
    for (int i = 0; i < WAITS_COUNTED; i++) {
        g_avail = 0;
        g_go = 1;
        CHECK_INT(select_read(fd, WAIT_SLICE_MS), 1);
        while (g_go) usleep(50);
        drain_evt(fd);
    }
    CHECK(heap_calls == before);

    g_poker_quit = true;
    pthread_join(th, NULL);
    duneos_vfs_close(&g_v, fd);
}

/* ---- blocking reads (DEVREAD-01) ----------------------------------------------- */

typedef struct {
    int         fd;
    osal_task_t task;
    ssize_t     rc;
    char        byte;
    bool        stop_first;
    volatile bool done;
} reader_t;

static void reader_main(void *raw)
{
    reader_t *r = raw;
    r->task = osal_task_current();
    if (r->stop_first) g_stop_task = r->task;
    r->rc = duneos_vfs_read(&g_v, r->fd, &r->byte, 1);
    r->done = true;
}

static osal_task_t start_reader(reader_t *r)
{
    osal_task_t h;
    osal_task_config_t cfg = { .name = "reader", .func = reader_main, .arg = r };
    CHECK_INT(osal_task_create(&cfg, &h), 0);
    return h;
}

static void test_a_blocked_read_returns_data_when_it_arrives(void)
{
    int fd = open_dev("evt");
    for (int isr = 0; isr < 2; isr++) {
        g_avail = 0;
        reader_t r = { .fd = fd };
        osal_task_t h = start_reader(&r);
        wait_for_waiters(1);
        CHECK(!r.done);

        poke_t p = { .avail = 1, .isr = isr };
        pthread_t th;
        CHECK_INT(pthread_create(&th, NULL, poke, &p), 0);
        pthread_join(th, NULL);
        end_task(h, &r.done);
        CHECK_INT((int)r.rc, 1);
        CHECK_INT(r.byte, 'k');
        CHECK_INT(duneos_vfs_wait_active(&g_v.waits), 0);
    }
    duneos_vfs_close(&g_v, fd);
}

/* A pthread blocked in a /dev read at an app's exit must be deletable: the
 * readiness wait is outside any kernel section, the driver's read inside one. */
static void test_the_readiness_wait_is_outside_a_section_and_the_read_inside(void)
{
    int fd = open_dev("evt");
    g_avail = 0;
    g_read_depth = -1;
    duneos_vfs_section_enter_hook = sec_enter;
    duneos_vfs_section_leave_hook = sec_leave;

    reader_t r = { .fd = fd };
    osal_task_t h = start_reader(&r);
    wait_for_waiters(1);
    CHECK_INT(g_sec_depth, 0);

    poke_t p = { .avail = 1 };
    pthread_t th;
    CHECK_INT(pthread_create(&th, NULL, poke, &p), 0);
    pthread_join(th, NULL);
    end_task(h, &r.done);
    CHECK_INT((int)r.rc, 1);
    CHECK_INT(g_read_depth, 1);
    CHECK_INT(g_sec_depth, 0);

    duneos_vfs_section_enter_hook = NULL;
    duneos_vfs_section_leave_hook = NULL;
    duneos_vfs_close(&g_v, fd);
}

static void test_a_write_that_waits_for_a_peer_runs_outside_a_section(void)
{
    duneos_vfs_section_enter_hook = sec_enter;
    duneos_vfs_section_leave_hook = sec_leave;

    int fd = open_dev("pipe");
    CHECK_INT(duneos_vfs_write(&g_v, fd, "a", 1), 1);
    CHECK_INT(g_write_depth, 0);
    CHECK_INT(g_sec_depth, 0);
    duneos_vfs_close(&g_v, fd);

    duneos_vfs_section_enter_hook = NULL;
    duneos_vfs_section_leave_hook = NULL;
}

/* A driver with no readiness hook (uart, i2c, dsp capture) still takes its own lock and
 * writes into the caller's buffer in read: it runs in a section, and only a driver that
 * declares read_waits reads outside one. */
static void test_a_read_runs_in_a_section_unless_the_driver_waits_for_a_peer(void)
{
    duneos_vfs_section_enter_hook = sec_enter;
    duneos_vfs_section_leave_hook = sec_leave;
    char c;

    int fd = open_dev("plain");
    g_plain_depth = -1;
    CHECK_INT(duneos_vfs_read(&g_v, fd, &c, 1), 0);
    CHECK_INT(g_plain_depth, 1);
    CHECK_INT(g_sec_depth, 0);
    duneos_vfs_close(&g_v, fd);

    fd = open_dev("peer");
    g_peer_depth = -1;
    CHECK_INT(duneos_vfs_read(&g_v, fd, &c, 1), 0);
    CHECK_INT(g_peer_depth, 0);
    CHECK_INT(g_sec_depth, 0);
    duneos_vfs_close(&g_v, fd);

    duneos_vfs_section_enter_hook = NULL;
    duneos_vfs_section_leave_hook = NULL;
}

static void test_a_readable_device_reads_without_a_waiter(void)
{
    int fd = open_dev("evt");
    g_avail = 1;
    char c;
    CHECK_INT(duneos_vfs_read(&g_v, fd, &c, 1), 1);
    CHECK_INT(g_avail, 0);
    duneos_vfs_close(&g_v, fd);
}

static void test_a_stop_wake_ends_a_blocked_read_without_data(void)
{
    int fd = open_dev("evt");
    g_avail = 0;
    reader_t r = { .fd = fd };
    osal_task_t h = start_reader(&r);
    wait_for_waiters(1);

    g_stop_task = r.task;
    CHECK_INT(duneos_vfs_wake_task(&g_v, r.task), 1);
    end_task(h, &r.done);
    g_stop_task = NULL;
    CHECK_INT((int)r.rc, -EINTR);
    CHECK_INT(g_avail, 0);
    CHECK_INT(duneos_vfs_wait_active(&g_v.waits), 0);
    duneos_vfs_close(&g_v, fd);
}

static void test_a_stop_pending_before_the_wait_is_seen(void)
{
    int fd = open_dev("evt");
    g_avail = 0;
    /* The request exists before the task has a waiter, so no wake can find it:
     * the wait itself must look. */
    reader_t r = { .fd = fd, .stop_first = true };
    osal_task_t h = start_reader(&r);
    end_task(h, &r.done);
    g_stop_task = NULL;
    CHECK_INT((int)r.rc, -EINTR);
    CHECK_INT(duneos_vfs_wait_active(&g_v.waits), 0);
    duneos_vfs_close(&g_v, fd);
}

static void test_a_stop_for_another_task_does_not_end_a_read(void)
{
    int fd = open_dev("evt");
    g_avail = 0;
    reader_t r = { .fd = fd };
    osal_task_t h = start_reader(&r);
    wait_for_waiters(1);

    int other;
    CHECK_INT(duneos_vfs_wake_task(&g_v, &other), 0);
    usleep(20000);
    CHECK(!r.done);

    poke_t p = { .avail = 1 };
    pthread_t th;
    CHECK_INT(pthread_create(&th, NULL, poke, &p), 0);
    pthread_join(th, NULL);
    end_task(h, &r.done);
    CHECK_INT((int)r.rc, 1);
    duneos_vfs_close(&g_v, fd);
}

static void test_a_nonblocking_fd_never_waits(void)
{
    duneos_vfs_t *v = &g_v;
    int fd = duneos_vfs_open(v, "/dev/evt", O_RDONLY | O_NONBLOCK, 0);
    CHECK(fd >= 0);
    g_avail = 0;
    char c;
    CHECK_INT(duneos_vfs_read(v, fd, &c, 1), -EAGAIN);
    CHECK_INT(duneos_vfs_wait_active(&v->waits), 0);
    g_avail = 1;
    CHECK_INT(duneos_vfs_read(v, fd, &c, 1), 1);
    duneos_vfs_close(v, fd);
}

static void test_a_driver_without_readiness_reads_as_before(void)
{
    int fd = open_dev("sink");
    char c;
    CHECK_INT(duneos_vfs_read(&g_v, fd, &c, 1), -EIO);
    CHECK_INT(duneos_vfs_wait_active(&g_v.waits), 0);
    duneos_vfs_close(&g_v, fd);
}

static void test_a_full_waiter_table_lets_the_driver_block_as_before(void)
{
    int fd = open_dev("evt");
    g_avail = 0;
    duneos_vfs_wait_set_t watch = { 0 };
    int idx[DUNEOS_VFS_WAIT_MAX];
    for (int i = 0; i < DUNEOS_VFS_WAIT_MAX; i++) {
        idx[i] = duneos_vfs_wait_begin(&g_v.waits, &watch, &watch);
        CHECK(idx[i] >= 0);
    }
    char c;
    CHECK_INT(duneos_vfs_read(&g_v, fd, &c, 1), -EAGAIN);   /* the driver's own answer */
    for (int i = 0; i < DUNEOS_VFS_WAIT_MAX; i++) duneos_vfs_wait_end(&g_v.waits, idx[i]);
    duneos_vfs_close(&g_v, fd);
}

static void test_a_blocked_read_allocates_nothing(void)
{
    int fd = open_dev("evt");
    pthread_t th;
    g_poker_quit = false;
    CHECK_INT(pthread_create(&th, NULL, poker, NULL), 0);

    unsigned long before = heap_calls;
    for (int i = 0; i < WAITS_COUNTED; i++) {
        g_avail = 0;
        g_go = 1;
        char c;
        CHECK_INT(duneos_vfs_read(&g_v, fd, &c, 1), 1);
        while (g_go) usleep(50);
    }
    CHECK(heap_calls == before);

    g_poker_quit = true;
    pthread_join(th, NULL);
    duneos_vfs_close(&g_v, fd);
}

int main(void)
{
    duneos_vfs_core_init(&g_v);
    CHECK_INT(duneos_vfs_mount_dev(), 0);
    CHECK_INT(duneos_dev_register(&drv_evt), 0);
    CHECK_INT(duneos_dev_register(&drv_sink), 0);
    CHECK_INT(duneos_dev_register(&drv_pipe), 0);
    CHECK_INT(duneos_dev_register(&drv_raw), 0);
    CHECK_INT(duneos_dev_register(&drv_plain), 0);
    CHECK_INT(duneos_dev_register(&drv_peer), 0);
    CHECK_INT(duneos_dev_register(&drv_busy), 0);

    test_a_device_opens_reads_and_writes_as_a_native_fd();
    test_both_failure_conventions_become_minus_errno();
    test_the_mount_root_and_the_nodes_stat_and_list();
    test_a_readable_device_returns_at_once_without_a_waiter();
    test_a_task_notify_wakes_a_select();
    test_an_isr_notify_wakes_a_select();
    test_a_notify_for_another_driver_wakes_nothing();
    test_a_timeout_is_never_early();
    test_a_dupd_fd_is_notified_too();
    test_write_is_ready_for_a_writer_and_not_for_a_reader_only_device();
    test_a_set_of_readers_and_writers_reports_each_bit();
    test_a_stop_wake_ends_a_devfs_wait_with_eintr();
    test_a_stop_wake_only_touches_its_own_task();
    test_a_reaped_waiter_is_never_notified();
    test_a_full_waiter_table_is_enomem_not_a_spin();
    test_a_set_mixing_devfs_and_a_passthrough_fd_is_refused();
    test_a_wait_allocates_nothing();
    test_a_blocked_read_returns_data_when_it_arrives();
    test_a_write_that_waits_for_a_peer_runs_outside_a_section();
    test_a_read_runs_in_a_section_unless_the_driver_waits_for_a_peer();
    test_a_readable_device_reads_without_a_waiter();
    test_a_stop_wake_ends_a_blocked_read_without_data();
    test_a_stop_pending_before_the_wait_is_seen();
    test_a_stop_for_another_task_does_not_end_a_read();
    test_a_nonblocking_fd_never_waits();
    test_the_readiness_wait_is_outside_a_section_and_the_read_inside();
    test_a_driver_without_readiness_reads_as_before();
    test_a_full_waiter_table_lets_the_driver_block_as_before();
    test_a_blocked_read_allocates_nothing();
    return t_report("test_vfs_devfs");
}
