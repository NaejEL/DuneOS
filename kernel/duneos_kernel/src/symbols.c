#include "duneos/abi.h"
#include "duneos/section.h"
#include "duneos/supervisor.h"
#include "duneos/idle_guard.h"
#include "duneos/meminfo.h"
#include "duneos/vfs.h"
#include "duneos/vfs_posix.h"
#include "duneos/vfs_dispatch.h"
#include "duneos/settime.h"
#include "duneos/posix_time.h"
#include "duneos/supervisor_policy.h"
#include "duneos/lazy_sync.h"
#include "duneos/osal.h"
#include "duneos/sd_admin.h"
#include "duneos/tty_stdin.h"
#include "duneos/hal_random.h"

#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include "duneos/bin_args.h"
#include <stdarg.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <dirent.h>
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <sys/select.h>

#include "duneos/task.h"
#include "duneos/sys_backend.h"

#ifdef CONFIG_DUNEOS_DRV_WIFI
#include "duneos/wifi.h"
#endif
#ifdef CONFIG_DUNEOS_NET
#include "lwip/sockets.h"
#include "lwip/netdb.h"
#include "lwip/inet.h"
#include "duneos/vfs_socket.h"
#include "duneos/netdev.h"
#endif

#include "duneos/net.h"   /* duneos_net_info_t + the eth/wifi info getters */
#include "duneos/vfs_poll.h"   /* after the lwip headers: lwIP's pollfd wins */
#include <errno.h>

#ifdef CONFIG_DUNEOS_DRV_USB_CDC
/* SPEC-usb-01 — defined in src/drivers/usb/drv_usb.c under the same guard. */
void duneos_reboot_download(void);
void duneos_usb_set_boot_mode(int mode);
#endif

/* When a transport's driver is absent, still provide its info getter as an
 * -ENODEV stub so net tools (ifconfig) resolve their symbols and load on any
 * board, then report that interface as down. */
#ifndef CONFIG_DUNEOS_DRV_ETH
int duneos_eth_get_info(duneos_net_info_t *info) { (void)info; return -ENODEV; }
#endif
#ifndef CONFIG_DUNEOS_DRV_WIFI
int duneos_wifi_get_info(duneos_net_info_t *info);
int duneos_wifi_get_info(duneos_net_info_t *info) { (void)info; return -ENODEV; }
#endif
#ifndef CONFIG_DUNEOS_NET

/* No network layer on this board: no interface to list. */
int duneos_getifaddrs(struct duneos_ifaddrs **ifap)
{
    if (!ifap) { errno = EFAULT; return -1; }
    *ifap = NULL;
    return 0;
}
void duneos_freeifaddrs(struct duneos_ifaddrs *ifa) { (void)ifa; }
unsigned duneos_if_nametoindex(const char *name) { (void)name; return 0; }
char *duneos_if_indextoname(unsigned index, char *name)
{
    (void)index; (void)name;
    errno = ENXIO;
    return NULL;
}
#endif

/*
 * Kernel export symbol table — the ABI contract between DuneOS and apps.
 *
 * Rules:
 *  - Export POSIX primitives, not implementation details.
 *  - No FreeRTOS symbols — apps must stay RTOS-agnostic.
 *  - No printf: the kernel's own would bypass the VFS; apps use write()/dprintf.
 *  - Use required_perm to gate access to sensitive operations.
 *
 * SYM(name, ptr)         — always allowed (required_perm = 0)
 * SYM_P(name, ptr, perm) — requires perm bits in app manifest
 *
 * Adding a symbol is backwards-compatible.
 * Removing or renaming requires a DUNEOS_ABI_VERSION bump.
 */

#define SYM(n, p)         { (n), (void *)(p), 0 }
#define SYM_P(n, p, perm) { (n), (void *)(p), (perm) }

extern int *__errno(void);   /* libc errno accessor — needed by any code that uses errno */

/* GCC soft-float / 64-bit runtime support — Xtensa has no 64-bit divide hw */
typedef long long          s_di_t;
typedef unsigned long long u_di_t;
extern s_di_t __divdi3(s_di_t, s_di_t);
extern s_di_t __moddi3(s_di_t, s_di_t);
extern u_di_t __udivdi3(u_di_t, u_di_t);
extern u_di_t __umoddi3(u_di_t, u_di_t);

/* rv32 without the A extension (ESP32-C3): GCC turns an atomic read-modify-write
 * into an __atomic_* libcall. ESP-IDF's esp_libc stdatomic.c implements them by
 * masking interrupts, which is kernel state, so they are exported rather than
 * linked into the app (POSIX-02). The asm label keeps GCC's builtin
 * declarations out of the way: only the address is taken. */
#if defined(__riscv) && !defined(__riscv_atomic)
#define DUNEOS_LIBCALL(name) extern void duneos_libcall_##name(void) __asm__(#name)
DUNEOS_LIBCALL(__atomic_exchange_1);
DUNEOS_LIBCALL(__atomic_compare_exchange_1);
DUNEOS_LIBCALL(__atomic_fetch_add_1);
DUNEOS_LIBCALL(__atomic_add_fetch_1);
DUNEOS_LIBCALL(__atomic_fetch_sub_1);
DUNEOS_LIBCALL(__atomic_sub_fetch_1);
DUNEOS_LIBCALL(__atomic_fetch_and_1);
DUNEOS_LIBCALL(__atomic_and_fetch_1);
DUNEOS_LIBCALL(__atomic_fetch_or_1);
DUNEOS_LIBCALL(__atomic_or_fetch_1);
DUNEOS_LIBCALL(__atomic_fetch_xor_1);
DUNEOS_LIBCALL(__atomic_xor_fetch_1);
DUNEOS_LIBCALL(__atomic_fetch_nand_1);
DUNEOS_LIBCALL(__atomic_nand_fetch_1);
DUNEOS_LIBCALL(__atomic_exchange_2);
DUNEOS_LIBCALL(__atomic_compare_exchange_2);
DUNEOS_LIBCALL(__atomic_fetch_add_2);
DUNEOS_LIBCALL(__atomic_add_fetch_2);
DUNEOS_LIBCALL(__atomic_fetch_sub_2);
DUNEOS_LIBCALL(__atomic_sub_fetch_2);
DUNEOS_LIBCALL(__atomic_fetch_and_2);
DUNEOS_LIBCALL(__atomic_and_fetch_2);
DUNEOS_LIBCALL(__atomic_fetch_or_2);
DUNEOS_LIBCALL(__atomic_or_fetch_2);
DUNEOS_LIBCALL(__atomic_fetch_xor_2);
DUNEOS_LIBCALL(__atomic_xor_fetch_2);
DUNEOS_LIBCALL(__atomic_fetch_nand_2);
DUNEOS_LIBCALL(__atomic_nand_fetch_2);
DUNEOS_LIBCALL(__atomic_exchange_4);
DUNEOS_LIBCALL(__atomic_compare_exchange_4);
DUNEOS_LIBCALL(__atomic_fetch_add_4);
DUNEOS_LIBCALL(__atomic_add_fetch_4);
DUNEOS_LIBCALL(__atomic_fetch_sub_4);
DUNEOS_LIBCALL(__atomic_sub_fetch_4);
DUNEOS_LIBCALL(__atomic_fetch_and_4);
DUNEOS_LIBCALL(__atomic_and_fetch_4);
DUNEOS_LIBCALL(__atomic_fetch_or_4);
DUNEOS_LIBCALL(__atomic_or_fetch_4);
DUNEOS_LIBCALL(__atomic_fetch_xor_4);
DUNEOS_LIBCALL(__atomic_xor_fetch_4);
DUNEOS_LIBCALL(__atomic_fetch_nand_4);
DUNEOS_LIBCALL(__atomic_nand_fetch_4);
DUNEOS_LIBCALL(__atomic_test_and_set);
#endif

/* duneos_exit is defined in supervisor.c and declared in supervisor.h */

/* nanosleep is not in the ESP-IDF libc — bridge via usleep */
/* TWDT-01: select, the sleeps and duneos_recv are the safe points where a
 * pending stop completes (ADR 060): the app leaves through its normal exit
 * path holding no driver lock, instead of being deleted wherever it is. */
/* POSIX-04 (ADR 064): a safe point where a caught signal ends the call with
 * EINTR. A stop that ends the app does not return from it. */
static bool eintr_point(void)
{
    if (!duneos_supervisor_signal_point()) return false;
    errno = EINTR;
    return true;
}

int duneos_select(int nfds, fd_set *r, fd_set *w, fd_set *e, struct timeval *tv)
{
    if (eintr_point()) return -1;
    int rc = select(nfds, r, w, e, tv);
    int err = errno;
    bool sig = duneos_supervisor_signal_point();
    if (sig && rc <= 0) {
        errno = EINTR;
        return -1;
    }
    errno = err;
    return rc;
}

#define USEC_PER_SEC      1000000LL
#define USEC_PER_MSEC     1000LL
#define NSEC_PER_USEC     1000L
#define CLOCK_RESOLUTION_NSEC      1000L   /* esp_timer and gettimeofday count microseconds */
#define STOP_SLICE_US     ((int64_t)DUNEOS_STOP_SLICE_MS * USEC_PER_MSEC)

static duneos_clock_now_t clock_now(void)
{
    struct timespec mono;
    struct timeval  real;
    clock_gettime(CLOCK_MONOTONIC, &mono);
    gettimeofday(&real, NULL);
    return (duneos_clock_now_t){
        .mono_us = (int64_t)mono.tv_sec * USEC_PER_SEC + mono.tv_nsec / NSEC_PER_USEC,
        .real_us = (int64_t)real.tv_sec * USEC_PER_SEC + real.tv_usec,
    };
}

/* POSIX-03: only an app's own task needs its waits cut in slices; a thread has
 * no stop to notice, so it waits in one piece as before. */
static int64_t wait_slice_us(void)
{
    return duneos_supervisor_in_app_task() ? STOP_SLICE_US : INT64_MAX;
}

static int64_t wait_step_us(int64_t left, int64_t slice)
{
    return left < slice ? left : slice;
}

/* clock_nanosleep(), and the sleeps behind it. A relative wait becomes a
 * deadline on the monotonic clock; a deadline on CLOCK_REALTIME is measured
 * again after every slice, so a clock set during the wait is followed. A signal
 * delivered at a slice ends the wait with EINTR and the time left in *left_us. */
static int clock_wait(clockid_t clk, int flags, const struct timespec *req,
                      int64_t *left_us)
{
    int64_t slice = wait_slice_us();
    bool    slot  = slice != INT64_MAX;
    duneos_clock_now_t now = clock_now();
    struct timespec until;
    int64_t us;
    int rc = duneos_clock_wait_us(clk, flags, req, &now, &us);
    if (rc) return rc;
    if (!(flags & TIMER_ABSTIME)) {
        duneos_clock_deadline(CLOCK_MONOTONIC, &now, us, &until);
        req   = &until;
        clk   = CLOCK_MONOTONIC;
        flags = TIMER_ABSTIME;
    }
    if (slot && duneos_supervisor_signal_point()) {
        if (left_us) *left_us = us;
        return EINTR;
    }
    while (us > 0) {
        int64_t step = wait_step_us(us, slice);
        usleep((useconds_t)(step > UINT32_MAX ? UINT32_MAX : step));
        bool sig = slot && duneos_supervisor_signal_point();
        now = clock_now();
        rc = duneos_clock_wait_us(clk, flags, req, &now, &us);
        if (rc) return rc;
        if (sig && us > 0) {
            if (left_us) *left_us = us;
            return EINTR;
        }
    }
    return 0;
}

static int sleep_us(uint64_t us, int64_t *left_us)
{
    struct timespec ts = {
        .tv_sec  = (time_t)(us / USEC_PER_SEC),
        .tv_nsec = (long)(us % USEC_PER_SEC) * NSEC_PER_USEC,
    };
    return clock_wait(CLOCK_MONOTONIC, 0, &ts, left_us);
}

static void timespec_from_us(int64_t us, struct timespec *ts)
{
    ts->tv_sec  = (time_t)(us / USEC_PER_SEC);
    ts->tv_nsec = (long)(us % USEC_PER_SEC) * NSEC_PER_USEC;
}

int duneos_usleep(useconds_t us)
{
    int64_t left = 0;
    int rc = sleep_us(us, &left);
    if (rc == EINTR) {
        errno = EINTR;
        return -1;
    }
    duneos_supervisor_stop_point();
    return 0;
}

/* ESP-IDF's pthread_rwlock_init answers ENOSYS to any non-NULL attribute
 * object, and the only attribute a rwlock has (process-shared) means nothing
 * here: an initialised attribute is the same lock as none. */
static int duneos_pthread_rwlock_init(pthread_rwlock_t *rw, const pthread_rwlockattr_t *attr)
{
    (void)attr;
    int rc = pthread_rwlock_init(rw, NULL);
    if (rc == 0) duneos_supervisor_lazy_note(DUNEOS_LAZY_RWLOCK, rw, (uintptr_t)*rw);
    return rc;
}

/* The lazy init builds its object in a local and publishes it, so it must not record. */
static int rwlock_make_unrecorded(pthread_rwlock_t *rw)
{
    return pthread_rwlock_init(rw, NULL);
}

static void rwlock_drop_unrecorded(pthread_rwlock_t *rw)
{
    pthread_rwlock_destroy(rw);
}
/* The export row keeps its name (the symbol table is the ABI, and its rows are
 * compared as text); from here on the name means the wrapper. */
#define pthread_rwlock_init duneos_pthread_rwlock_init

unsigned int duneos_sleep(unsigned int s)
{
    int64_t left = 0;
    int rc = sleep_us((uint64_t)s * USEC_PER_SEC, &left);
    if (rc == EINTR)
        return (unsigned int)((left + USEC_PER_SEC - 1) / USEC_PER_SEC);
    duneos_supervisor_stop_point();
    return 0;
}

int duneos_nanosleep(const struct timespec *req, struct timespec *rem)
{
    if (!req) { errno = EFAULT; return -1; }
    int64_t left = 0;
    int rc = clock_wait(CLOCK_MONOTONIC, 0, req, &left);
    if (rc) {
        if (rc == EINTR && rem) timespec_from_us(left, rem);
        errno = rc;
        return -1;
    }
    duneos_supervisor_stop_point();
    if (rem) { rem->tv_sec = 0; rem->tv_nsec = 0; }
    return 0;
}

static int duneos_clock_nanosleep(clockid_t clk, int flags, const struct timespec *req,
                           struct timespec *rem)
{
    if (!req) return EFAULT;
    int64_t left = 0;
    int rc = clock_wait(clk, flags, req, &left);
    if (rc) {
        if (rc == EINTR && rem && !(flags & TIMER_ABSTIME)) timespec_from_us(left, rem);
        return rc;
    }
    duneos_supervisor_stop_point();
    if (rem && !(flags & TIMER_ABSTIME)) { rem->tv_sec = 0; rem->tv_nsec = 0; }
    return 0;
}

static int duneos_clock_getres(clockid_t clk, struct timespec *res)
{
    if (!duneos_clock_supported(clk)) { errno = EINVAL; return -1; }
    if (res) { res->tv_sec = 0; res->tv_nsec = CLOCK_RESOLUTION_NSEC; }
    return 0;
}

static int duneos_clock_settime(clockid_t clk, const struct timespec *ts)
{
    struct timeval tv;
    if (clk != CLOCK_REALTIME) { errno = EINVAL; return -1; }
    if (!ts || !duneos_supervisor_check_user_ptr(ts, sizeof(*ts))) {
        errno = EFAULT;
        return -1;
    }
    int rc = duneos_timespec_to_timeval(ts, &tv);
    if (rc) { errno = rc; return -1; }
    return DUNEOS_SECTION(settimeofday(&tv, NULL));
}

/* ------------------------------------------------------------------------
 * POSIX-03: condition variables. ESP-IDF measures a cond's timeout against
 * gettimeofday whatever the attribute says, so the handle an app holds is ours:
 * the clock the cond was created with, and ESP-IDF's cond for the waiting.
 * ------------------------------------------------------------------------ */

typedef struct {
    pthread_cond_t inner;
    clockid_t      clock;
} dune_cond_t;

/* A static object's first use builds the object outside any lock and publishes it in a
 * short spinlock section (as ESP-IDF does): no lock is held across an allocation, so a thread
 * deleted mid-init can never leave one held. The loser of a race destroys its own copy. */
static osal_spinlock_t s_lazy_publish = OSAL_SPINLOCK_INIT;

static int dune_cond_new(const pthread_condattr_t *attr, dune_cond_t **out)
{
    clockid_t clk = CLOCK_REALTIME;
    if (attr) {
        if (!attr->is_initialized) return EINVAL;
        clk = (clockid_t)attr->clock;
        if (!duneos_clock_supported(clk)) return EINVAL;
    }
    dune_cond_t *d = malloc(sizeof(*d));
    if (!d) return ENOMEM;
    int rc = pthread_cond_init(&d->inner, NULL);
    if (rc != 0) {
        free(d);
        return rc;
    }
    d->clock = clk;
    *out = d;
    return 0;
}

static int dune_cond_get(pthread_cond_t *cond, dune_cond_t **out)
{
    if (!cond) return EINVAL;
    if (*cond == PTHREAD_COND_INITIALIZER) {
        dune_cond_t *d;
        int rc = dune_cond_new(NULL, &d);
        if (rc != 0) return rc;
        osal_critical_enter(&s_lazy_publish);
        bool won = (*cond == PTHREAD_COND_INITIALIZER);
        if (won) *cond = (pthread_cond_t)(uintptr_t)d;
        osal_critical_exit(&s_lazy_publish);
        if (won) {
            duneos_supervisor_lazy_note(DUNEOS_LAZY_COND, cond, (uintptr_t)d);
        } else {
            pthread_cond_destroy(&d->inner);
            free(d);
        }
    }
    *out = (dune_cond_t *)(uintptr_t)*cond;
    return 0;
}

static int duneos_pthread_cond_init(pthread_cond_t *cond, const pthread_condattr_t *attr)
{
    if (!cond) return EINVAL;
    dune_cond_t *d;
    int rc = dune_cond_new(attr, &d);
    if (rc == 0) {
        *cond = (pthread_cond_t)(uintptr_t)d;
        duneos_supervisor_lazy_note(DUNEOS_LAZY_COND, cond, (uintptr_t)d);
    }
    return rc;
}

static int duneos_pthread_cond_destroy(pthread_cond_t *cond)
{
    if (!cond) return EINVAL;
    if (*cond == PTHREAD_COND_INITIALIZER) return 0;
    dune_cond_t *d = (dune_cond_t *)(uintptr_t)*cond;
    int rc = pthread_cond_destroy(&d->inner);
    if (rc == 0) {
        *cond = PTHREAD_COND_INITIALIZER;
        duneos_supervisor_lazy_forget(cond);
        free(d);
    }
    return rc;
}

static int duneos_pthread_cond_signal(pthread_cond_t *cond)
{
    dune_cond_t *d;
    int rc = dune_cond_get(cond, &d);
    return rc ? rc : pthread_cond_signal(&d->inner);
}

static int duneos_pthread_cond_broadcast(pthread_cond_t *cond)
{
    dune_cond_t *d;
    int rc = dune_cond_get(cond, &d);
    return rc ? rc : pthread_cond_broadcast(&d->inner);
}

/* The wait, in slices on an app's own task: a slice that times out is a safe
 * point, not a return, and the wait resumes. `abstime` NULL waits for ever. */
static int cond_wait_until(dune_cond_t *d, pthread_mutex_t *mutex,
                           const struct timespec *abstime)
{
    int64_t slice = wait_slice_us();
    if (!abstime && slice == INT64_MAX) return pthread_cond_wait(&d->inner, mutex);
    for (;;) {
        duneos_clock_now_t now = clock_now();
        int64_t left = INT64_MAX;
        if (abstime) {
            int rc = duneos_cond_wait_us(d->clock, abstime, &now, &left);
            if (rc) return rc;
        }
        int64_t step = wait_step_us(left, slice);
        struct timespec until;
        duneos_clock_deadline(CLOCK_REALTIME, &now, step, &until);
        int rc = pthread_cond_timedwait(&d->inner, mutex, &until);
        if (rc != ETIMEDOUT) return rc;
        if (abstime && step == left) return ETIMEDOUT;
        /* A signal ends the wait as a spurious wakeup, the mutex held. */
        if (duneos_supervisor_signal_point_cond(mutex)) return 0;
    }
}

static int duneos_pthread_cond_wait(pthread_cond_t *cond, pthread_mutex_t *mutex)
{
    dune_cond_t *d;
    int rc = dune_cond_get(cond, &d);
    if (rc) return rc;
    if (duneos_supervisor_signal_point_cond(mutex)) return 0;
    return cond_wait_until(d, mutex, NULL);
}

static int duneos_pthread_cond_timedwait(pthread_cond_t *cond, pthread_mutex_t *mutex,
                                  const struct timespec *abstime)
{
    dune_cond_t *d;
    if (!abstime) return EINVAL;
    int rc = dune_cond_get(cond, &d);
    if (rc) return rc;
    if (duneos_supervisor_signal_point_cond(mutex)) return 0;
    return cond_wait_until(d, mutex, abstime);
}

/* ------------------------------------------------------------------------
 * POSIX-03: semaphores. sem_timedwait measures CLOCK_REALTIME, as POSIX says.
 * ------------------------------------------------------------------------ */

static int sem_wait_until(sem_t *sem, const struct timespec *abstime)
{
    int64_t slice = wait_slice_us();
    if (!abstime && slice == INT64_MAX) return sem_wait(sem);
    for (;;) {
        duneos_clock_now_t now = clock_now();
        int64_t left = INT64_MAX;
        if (abstime) {
            int rc = duneos_cond_wait_us(CLOCK_REALTIME, abstime, &now, &left);
            if (rc) { errno = rc; return -1; }
        }
        int64_t step = wait_step_us(left, slice);
        struct timespec until;
        duneos_clock_deadline(CLOCK_REALTIME, &now, step, &until);
        if (sem_timedwait(sem, &until) == 0) return 0;
        if (errno != ETIMEDOUT) return -1;
        if (abstime && step == left) return -1;
        if (eintr_point()) return -1;
    }
}

int duneos_sem_wait(void *sem)
{
    if (eintr_point()) return -1;
    return sem_wait_until((sem_t *)sem, NULL);
}

int duneos_sem_timedwait(void *sem, const struct timespec *abstime)
{
    if (!abstime) { errno = EINVAL; return -1; }
    if (eintr_point()) return -1;
    return sem_wait_until((sem_t *)sem, abstime);
}

/* MAIN-FIX-01 G1: a mutex or rwlock an app made is recorded, a static one at the
 * first lock, so the supervisor can destroy what the app never did when it exits.
 * The names below are ESP-IDF's until the defines that end this block. */

int duneos_lazy_sync_destroy(duneos_lazy_kind_t kind, uintptr_t handle)
{
    switch (kind) {
    case DUNEOS_LAZY_MUTEX: {
        pthread_mutex_t m = (pthread_mutex_t)handle;
        return pthread_mutex_destroy(&m);
    }
    case DUNEOS_LAZY_RWLOCK: {
        pthread_rwlock_t rw = (pthread_rwlock_t)handle;
        return pthread_rwlock_destroy(&rw);
    }
    case DUNEOS_LAZY_COND: {
        dune_cond_t *d = (dune_cond_t *)handle;
        int rc = pthread_cond_destroy(&d->inner);
        if (rc == 0) free(d);
        return rc;
    }
    }
    return EINVAL;
}

static int lazy_mutex_ready(pthread_mutex_t *m)
{
    if (!m) return EINVAL;
    if (*m != PTHREAD_MUTEX_INITIALIZER) return 0;
    pthread_mutex_t fresh = PTHREAD_MUTEX_INITIALIZER;
    int rc = pthread_mutex_init(&fresh, NULL);
    if (rc != 0) return rc;
    osal_critical_enter(&s_lazy_publish);
    bool won = (*m == PTHREAD_MUTEX_INITIALIZER);
    if (won) *m = fresh;
    osal_critical_exit(&s_lazy_publish);
    if (won) duneos_supervisor_lazy_note(DUNEOS_LAZY_MUTEX, m, (uintptr_t)fresh);
    else pthread_mutex_destroy(&fresh);
    return 0;
}

static int lazy_rwlock_ready(pthread_rwlock_t *rw)
{
    if (!rw) return EINVAL;
    if (*rw != PTHREAD_RWLOCK_INITIALIZER) return 0;
    pthread_rwlock_t fresh = PTHREAD_RWLOCK_INITIALIZER;
    int rc = rwlock_make_unrecorded(&fresh);
    if (rc != 0) return rc;
    osal_critical_enter(&s_lazy_publish);
    bool won = (*rw == PTHREAD_RWLOCK_INITIALIZER);
    if (won) *rw = fresh;
    osal_critical_exit(&s_lazy_publish);
    if (won) duneos_supervisor_lazy_note(DUNEOS_LAZY_RWLOCK, rw, (uintptr_t)fresh);
    else rwlock_drop_unrecorded(&fresh);
    return 0;
}

int duneos_pthread_mutex_init(pthread_mutex_t *m, const pthread_mutexattr_t *attr)
{
    int rc = pthread_mutex_init(m, attr);
    if (rc == 0) duneos_supervisor_lazy_note(DUNEOS_LAZY_MUTEX, m, (uintptr_t)*m);
    return rc;
}

int duneos_pthread_mutex_destroy(pthread_mutex_t *m)
{
    int rc = pthread_mutex_destroy(m);
    if (rc == 0) duneos_supervisor_lazy_forget(m);
    return rc;
}

int duneos_pthread_mutex_lock(pthread_mutex_t *m)
{
    int rc = lazy_mutex_ready(m);
    return rc ? rc : pthread_mutex_lock(m);
}

int duneos_pthread_mutex_trylock(pthread_mutex_t *m)
{
    int rc = lazy_mutex_ready(m);
    return rc ? rc : pthread_mutex_trylock(m);
}

static int duneos_pthread_mutex_timedlock(pthread_mutex_t *m, const struct timespec *abstime)
{
    int rc = lazy_mutex_ready(m);
    return rc ? rc : pthread_mutex_timedlock(m, abstime);
}

static int duneos_pthread_rwlock_destroy(pthread_rwlock_t *rw)
{
    int rc = pthread_rwlock_destroy(rw);
    if (rc == 0) duneos_supervisor_lazy_forget(rw);
    return rc;
}

static int duneos_pthread_rwlock_rdlock(pthread_rwlock_t *rw)
{
    int rc = lazy_rwlock_ready(rw);
    return rc ? rc : pthread_rwlock_rdlock(rw);
}

static int duneos_pthread_rwlock_tryrdlock(pthread_rwlock_t *rw)
{
    int rc = lazy_rwlock_ready(rw);
    return rc ? rc : pthread_rwlock_tryrdlock(rw);
}

static int duneos_pthread_rwlock_timedrdlock(pthread_rwlock_t *rw, const struct timespec *t)
{
    int rc = lazy_rwlock_ready(rw);
    return rc ? rc : pthread_rwlock_timedrdlock(rw, t);
}

static int duneos_pthread_rwlock_wrlock(pthread_rwlock_t *rw)
{
    int rc = lazy_rwlock_ready(rw);
    return rc ? rc : pthread_rwlock_wrlock(rw);
}

static int duneos_pthread_rwlock_trywrlock(pthread_rwlock_t *rw)
{
    int rc = lazy_rwlock_ready(rw);
    return rc ? rc : pthread_rwlock_trywrlock(rw);
}

static int duneos_pthread_rwlock_timedwrlock(pthread_rwlock_t *rw, const struct timespec *t)
{
    int rc = lazy_rwlock_ready(rw);
    return rc ? rc : pthread_rwlock_timedwrlock(rw, t);
}

static int duneos_pthread_rwlock_unlock(pthread_rwlock_t *rw)
{
    int rc = lazy_rwlock_ready(rw);
    return rc ? rc : pthread_rwlock_unlock(rw);
}

#define pthread_rwlock_unlock     duneos_pthread_rwlock_unlock
#define pthread_mutex_init        duneos_pthread_mutex_init
#define pthread_mutex_destroy     duneos_pthread_mutex_destroy
#define pthread_mutex_lock        duneos_pthread_mutex_lock
#define pthread_mutex_trylock     duneos_pthread_mutex_trylock
#define pthread_mutex_timedlock   duneos_pthread_mutex_timedlock
#define pthread_rwlock_destroy    duneos_pthread_rwlock_destroy
#define pthread_rwlock_rdlock     duneos_pthread_rwlock_rdlock
#define pthread_rwlock_tryrdlock  duneos_pthread_rwlock_tryrdlock
#define pthread_rwlock_timedrdlock duneos_pthread_rwlock_timedrdlock
#define pthread_rwlock_wrlock     duneos_pthread_rwlock_wrlock
#define pthread_rwlock_trywrlock  duneos_pthread_rwlock_trywrlock
#define pthread_rwlock_timedwrlock duneos_pthread_rwlock_timedwrlock

/* dprintf is absent from PicoLibc — implement via vsnprintf + write */
static int duneos_dprintf(int fd, const char *fmt, ...)
{
    duneos_idle_guard_point();
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n > 0) write(fd, buf, (size_t)n);
    return n;
}

/* open/close wrappers — track fds per app slot so the supervisor can close
 * anything a dying app left open (backlog: "Device fd pool leak on app
 * exit"). open() is variadic; mode is only read when O_CREAT asks for it,
 * mirroring the libc. */
static int duneos_open(const char *path, int flags, ...)
{
    duneos_idle_guard_point();
    /* One "open" symbol serves reads, writes and device nodes, so the bits are
     * checked here, at call time, rather than at symbol resolution (ADR 046,
     * ADR 047). */
    if (duneos_supervisor_fs_permit(DUNEOS_FS_OP_OPEN, path, flags) < 0) {
        errno = EACCES;
        return -1;
    }
    int mode = 0;
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = va_arg(ap, int);
        va_end(ap);
    }
    char child_args[sizeof(DUNEOS_EXEC_ARGS_PATH) + 12];
    path = duneos_supervisor_child_args_open(path, flags, child_args, sizeof(child_args));
    /* One section around the hold, the open and the bookkeeping: the open's own
     * section ends inside it, so no exit point falls between the open and the
     * binding of the fd. */
    duneos_supervisor_io_enter();
    int held = sd_admin_hold(path);
    if (held < 0) {
        duneos_supervisor_io_leave();
        errno = -held;
        return -1;
    }
    int fd = open(path, flags, mode);
    int oe = errno;
    int rc = sd_admin_fd_bind(held, fd);
    if (rc < 0) {
        close(fd);
        duneos_supervisor_io_leave();
        errno = -rc;
        return -1;
    }
    if (fd >= 0) duneos_supervisor_track_fd(fd);
    if (fd >= 0 && path == child_args) unlink(path);    /* read once: it goes with this fd */
    duneos_supervisor_io_leave();
    errno = oe;
    return fd;
}

/* stat and opendir: the same call-time check as libdune's path (ADR 047). */
static int duneos_stat(const char *path, struct stat *st)
{
    duneos_idle_guard_point();
    if (duneos_supervisor_fs_permit(DUNEOS_FS_OP_STAT, path, 0) < 0) {
        errno = EACCES;
        return -1;
    }
    return stat(path, st);
}

static DIR *duneos_opendir(const char *path)
{
    duneos_idle_guard_point();
    if (duneos_supervisor_fs_permit(DUNEOS_FS_OP_OPENDIR, path, 0) < 0) {
        errno = EACCES;
        return NULL;
    }
    duneos_supervisor_io_enter();
    int held = sd_admin_hold(path);
    if (held < 0) {
        duneos_supervisor_io_leave();
        errno = -held;
        return NULL;
    }
    DIR *d = opendir(path);
    if (sd_admin_dir_bind(held, d) < 0) {
        closedir(d);
        duneos_supervisor_io_leave();
        errno = EMFILE;
        return NULL;
    }
    if (d) duneos_supervisor_track_dir(d);
    int oe = errno;
    duneos_supervisor_io_leave();
    errno = oe;
    return d;
}

static int duneos_closedir(DIR *d)
{
    duneos_supervisor_io_enter();
    if (!duneos_vfs_dir_is_open(duneos_vfs_get(), d)) {
        duneos_supervisor_io_leave();
        errno = EBADF;
        return -1;
    }
    int counted = sd_admin_dir_unbind(d);
    int r = closedir(d);
    int e = errno;
    sd_admin_release(counted);
    duneos_supervisor_io_leave();
    errno = e;
    return r;
}

static off_t duneos_lseek_guarded(int fd, off_t off, int whence)
{
    duneos_idle_guard_point();
    return duneos_lseek(fd, off, whence);
}

static int duneos_ioctl_guarded(int fd, int cmd, void *arg)
{
    duneos_idle_guard_point();
    return duneos_ioctl(fd, cmd, arg);
}

static struct dirent *duneos_readdir_guarded(DIR *dir)
{
    duneos_idle_guard_point();
    return duneos_readdir(dir);
}

static int duneos_fstat_guarded(int fd, struct stat *st)
{
    duneos_idle_guard_point();
    return duneos_fstat(fd, st);
}

static int duneos_unlink_guarded(const char *path)
{
    duneos_idle_guard_point();
    return duneos_unlink(path);
}

static int duneos_rename_guarded(const char *from, const char *to)
{
    duneos_idle_guard_point();
    return duneos_rename(from, to);
}

static int duneos_mkdir_guarded(const char *path, mode_t mode)
{
    duneos_idle_guard_point();
    return duneos_mkdir(path, mode);
}

static int duneos_rmdir_guarded(const char *path)
{
    duneos_idle_guard_point();
    return duneos_rmdir(path);
}

static int duneos_close(int fd)
{
    duneos_idle_guard_point();
    duneos_supervisor_untrack_fd(fd);
    duneos_supervisor_io_enter();
    int counted = sd_admin_fd_unbind(fd);
    int r = close(fd);
    int e = errno;
    sd_admin_release(counted);
    duneos_supervisor_io_leave();
    errno = e;
    return r;
}

/* dup/dup2 are static inline in the ESP-IDF libc — cannot take their address.
 * Idle guard: dup only copies an fd-table entry, closedir only frees a handle and
 * fcntl only reads or sets fd flags (none reaches a file or device), so they are
 * not asked; dup2 closes its target, which flushes a file, so it is. */
static int duneos_dup(int fd)
{
    duneos_supervisor_io_enter();
    int nfd = fcntl(fd, F_DUPFD, 0);
    int e = errno;
    if (nfd >= 0) {
        if (sd_admin_fd_dup(fd, nfd) < 0) {
            close(nfd);
            duneos_supervisor_io_leave();
            errno = EMFILE;
            return -1;
        }
        duneos_supervisor_track_fd(nfd);
    }
    duneos_supervisor_io_leave();
    errno = e;
    return nfd;
}
static int duneos_dup2(int fd, int newfd)
{
    duneos_idle_guard_point();
    if (fcntl(fd, F_GETFD) < 0) return -1;
    if (newfd < 0 || newfd >= DUNEOS_VFS_FD_MAX) {
        errno = EBADF;
        return -1;
    }
    if (fd == newfd) return newfd;
    duneos_supervisor_io_enter();
    duneos_supervisor_untrack_fd(newfd);
    int counted = sd_admin_fd_unbind(newfd);
    int rc = duneos_vfs_dup2(duneos_vfs_get(), fd, newfd);
    if (rc < 0) {
        if (counted) sd_admin_fd_bind(counted, newfd);
        if (fcntl(newfd, F_GETFD) >= 0) duneos_supervisor_track_fd(newfd);
        duneos_supervisor_io_leave();
        errno = -rc;
        return -1;
    }
    sd_admin_release(counted);
    if (sd_admin_fd_dup(fd, newfd) < 0) {
        close(newfd);
        duneos_supervisor_io_leave();
        errno = EMFILE;
        return -1;
    }
    duneos_supervisor_track_fd(newfd);
    duneos_supervisor_io_leave();
    return newfd;
}

/* loader.c (duneos_loader component) — forward-declared to avoid circular include */
int       duneos_loader_load(const char *path, duneos_app_t **out_app);
int       duneos_loader_run(duneos_app_t *app);
esp_err_t duneos_loader_run_captured(duneos_app_t *app, char **out_buf, size_t *out_len);
typedef void (*duneos_shell_sink_fn)(const char *data, int len, void *ctx);
esp_err_t duneos_loader_run_captured_streamed(duneos_app_t *app,
                                              duneos_shell_sink_fn sink, void *ctx);
int       duneos_loader_get_captured_exit_code(void);
void      duneos_loader_unload(duneos_app_t *app);
const duneos_app_manifest_t *duneos_loader_get_manifest(const duneos_app_t *app);


/* Calls that take a lock of the kernel, a file system or the loader run in a kernel
 * section (section.h): a task deleted inside would leave the lock to a task that is
 * gone. */
static int sec_loader_load(const char *path, duneos_app_t **out_app)
{
    return DUNEOS_SECTION(duneos_loader_load(path, out_app));
}

static void sec_loader_unload(duneos_app_t *app)
{
    duneos_supervisor_io_enter();
    duneos_loader_unload(app);
    duneos_supervisor_io_leave();
}

static int sec_vfs_list_mounts(char (*out)[32], int max)
{
    return DUNEOS_SECTION(duneos_vfs_list_mounts(out, max));
}

static int sec_fs_info(const char *path, uint64_t *total, uint64_t *freeb)
{
    return DUNEOS_SECTION(duneos_fs_info(path, total, freeb));
}

static bool sec_vfs_flash_available(void)
{
    return DUNEOS_SECTION(duneos_vfs_flash_available());
}

static bool sec_vfs_sd_available(void)
{
    return DUNEOS_SECTION(duneos_vfs_sd_available());
}

#ifdef CONFIG_DUNEOS_DRV_USB_CDC
static void sec_usb_set_boot_mode(int mode)
{
    duneos_supervisor_io_enter();
    duneos_usb_set_boot_mode(mode);
    duneos_supervisor_io_leave();
}
#endif

#ifdef CONFIG_DUNEOS_NET
/* Socket creators return native fds — track them like open() so the
 * supervisor reclaims sockets a dying app left behind. close() (routed
 * through duneos_close) untracks them. */
static int duneos_socket(int domain, int type, int protocol)
{
    duneos_supervisor_io_enter();
    int fd = duneos_sock_socket(domain, type, protocol);
    int e = errno;
    if (fd >= 0) duneos_supervisor_track_fd(fd);
    duneos_supervisor_io_leave();
    errno = e;
    return fd;
}

static int duneos_accept(int s, struct sockaddr *addr, socklen_t *addrlen)
{
    return duneos_sock_accept_adopt(s, addr, addrlen, duneos_supervisor_track_fd);
}
#else
/* drivers/net/netdev_nosocket.c */
int duneos_socket_absent(int domain, int type, int protocol);

static int duneos_socket(int domain, int type, int protocol)
{
    return duneos_socket_absent(domain, type, protocol);
}
#endif /* CONFIG_DUNEOS_NET */

/* A blocking read of a /dev node waits where a stop request can wake it and
 * returns -1/EINTR; the stop completes here, like the select wrapper's (ADR 060). */
ssize_t duneos_read_safe_point(int fd, void *buf, size_t len)
{
    ssize_t r = read(fd, buf, len);
    if (r < 0 && errno == EINTR) {
        duneos_supervisor_stop_point();
        errno = EINTR;
    }
    return r;
}

/* The terminal's read of fd 0 ended with EINTR: the stop completes here, as for a /dev node. */
ssize_t duneos_read_term_point(ssize_t r)
{
    if (r < 0 && errno == EINTR) {
        duneos_supervisor_stop_point();
        errno = EINTR;
    }
    return r;
}

/* Phase 20/22 — syscall wrappers with pointer validation */
static ssize_t duneos_read(int fd, void *buf, size_t len)
{
    duneos_idle_guard_point();
    if (!duneos_supervisor_check_app_writable_ptr(buf, len)) { errno = EFAULT; return -1; }
    int stdio = duneos_supervisor_child_stdio(&fd, false);
    if (stdio > 0) return 0;
    if (stdio < 0) { errno = -stdio; return -1; }
    ssize_t term;
    if (fd == 0 && duneos_tty_stdin_read(buf, len, &term)) return duneos_read_term_point(term);
    if (!sd_admin_fd_on_sd(fd)) return duneos_read_safe_point(fd, buf, len);
    duneos_supervisor_io_enter();
    ssize_t r = read(fd, buf, len);
    int e = errno;
    duneos_supervisor_io_leave();
    errno = e;
    return r;
}

static ssize_t duneos_write(int fd, const void *buf, size_t len)
{
    duneos_idle_guard_point();
    if (!duneos_supervisor_check_user_ptr(buf, len)) { errno = EFAULT; return -1; }
    int stdio = duneos_supervisor_child_stdio(&fd, true);
    if (stdio < 0) { errno = -stdio; return -1; }
    if (!sd_admin_fd_on_sd(fd)) return write(fd, buf, len);
    duneos_supervisor_io_enter();
    ssize_t r = write(fd, buf, len);
    int e = errno;
    duneos_supervisor_io_leave();
    errno = e;
    return r;
}

static bool settime_ptr_ok(const void *p, size_t len)
{
    return duneos_supervisor_check_user_ptr(p, len);
}

static int settime_set(const struct timeval *tv)
{
    return settimeofday(tv, NULL);
}

static int duneos_settimeofday(const struct timeval *tv, const void *tz)
{
    return DUNEOS_SECTION(duneos_settime_apply(tv, tz, settime_ptr_ok, settime_set));
}

static const duneos_symbol_t s_symbol_table[] = {

    /* ------------------------------------------------------------------ */
    /* POSIX — file I/O                                                    */
    /* ------------------------------------------------------------------ */
    SYM("open",         duneos_open    ),
    SYM("close",        duneos_close   ),
    SYM("read",         duneos_read    ),
    SYM("write",        duneos_write   ),
    SYM("lseek",        duneos_lseek_guarded),
    SYM("fstat",        duneos_fstat_guarded),
    SYM("stat",         duneos_stat),
    /* The native VFS select: waits on /dev, /tmp and socket fds together on its
     * own queues. No NET permission needed for device I/O. */
    SYM("select",       duneos_select    ),
    /* select() with a pollfd array: the same waits; needs no NET permission. */
    SYM("poll",         duneos_poll      ),
    SYM_P("unlink",     duneos_unlink_guarded, DUNEOS_PERM_FS_WRITE),
    SYM_P("rename",     duneos_rename_guarded, DUNEOS_PERM_FS_WRITE),
    SYM("dup",          duneos_dup ),
    SYM("dup2",         duneos_dup2),
    SYM("fcntl",        duneos_fcntl),
    SYM("dprintf",      duneos_dprintf),
    SYM("ioctl",        duneos_ioctl_guarded),

    /* ------------------------------------------------------------------ */
    /* POSIX — directory                                                   */
    /* ------------------------------------------------------------------ */
    SYM_P("opendir",    duneos_opendir, DUNEOS_PERM_FS_READ),
    SYM_P("readdir",    duneos_readdir_guarded, DUNEOS_PERM_FS_READ),
    SYM("closedir",     duneos_closedir),
    SYM_P("mkdir",      duneos_mkdir_guarded, DUNEOS_PERM_FS_WRITE),
    SYM_P("rmdir",      duneos_rmdir_guarded, DUNEOS_PERM_FS_WRITE),

    /* ------------------------------------------------------------------ */
    /* POSIX — memory (per-app heap when configured, global heap fallback) */
    /* ------------------------------------------------------------------ */
    SYM("malloc",       duneos_supervisor_app_malloc  ),
    SYM("free",         duneos_supervisor_app_free    ),
    SYM("realloc",      duneos_supervisor_app_realloc ),
    SYM("calloc",       duneos_supervisor_app_calloc  ),

    /* ------------------------------------------------------------------ */
    /* POSIX — threads & synchronisation                                   */
    /* ------------------------------------------------------------------ */
    SYM("pthread_create",           pthread_create           ),
    SYM("pthread_join",             duneos_supervisor_pthread_join),
    SYM("pthread_exit",             duneos_supervisor_pthread_exit),
    SYM("pthread_self",             duneos_supervisor_pthread_self),
    SYM("pthread_detach",           duneos_supervisor_pthread_detach),
    SYM("pthread_once",             pthread_once             ),
    SYM("pthread_mutex_timedlock",  pthread_mutex_timedlock  ),
    SYM("sched_yield",              sched_yield              ),
    SYM("pthread_cond_init",        duneos_pthread_cond_init     ),
    SYM("pthread_cond_destroy",     duneos_pthread_cond_destroy  ),
    SYM("pthread_cond_signal",      duneos_pthread_cond_signal   ),
    SYM("pthread_cond_broadcast",   duneos_pthread_cond_broadcast),
    SYM("pthread_cond_wait",        duneos_pthread_cond_wait     ),
    SYM("pthread_cond_timedwait",   duneos_pthread_cond_timedwait),
    SYM("pthread_rwlock_init",      pthread_rwlock_init      ),
    SYM("pthread_rwlock_destroy",   pthread_rwlock_destroy   ),
    SYM("pthread_rwlock_rdlock",    pthread_rwlock_rdlock    ),
    SYM("pthread_rwlock_tryrdlock", pthread_rwlock_tryrdlock ),
    SYM("pthread_rwlock_timedrdlock", pthread_rwlock_timedrdlock),
    SYM("pthread_rwlock_wrlock",    pthread_rwlock_wrlock    ),
    SYM("pthread_rwlock_trywrlock", pthread_rwlock_trywrlock ),
    SYM("pthread_rwlock_timedwrlock", pthread_rwlock_timedwrlock),
    SYM("pthread_rwlock_unlock",    pthread_rwlock_unlock    ),
    SYM("pthread_mutex_init",       pthread_mutex_init       ),
    SYM("pthread_mutex_destroy",    pthread_mutex_destroy    ),
    SYM("pthread_mutex_lock",       pthread_mutex_lock       ),
    SYM("pthread_mutex_trylock",    pthread_mutex_trylock    ),
    SYM("pthread_mutex_unlock",     pthread_mutex_unlock     ),
    SYM("sem_init",                 sem_init                 ),
    SYM("sem_destroy",              sem_destroy              ),
    SYM("sem_wait",                 duneos_sem_wait          ),
    SYM("sem_timedwait",            duneos_sem_timedwait     ),
    SYM("sem_getvalue",             sem_getvalue             ),
    SYM("sem_trywait",              sem_trywait              ),
    SYM("sem_post",                 sem_post                 ),

    /* ------------------------------------------------------------------ */
    /* POSIX — time                                                        */
    /* ------------------------------------------------------------------ */
    SYM("clock_gettime",    clock_gettime    ),
    SYM("clock_getres",     duneos_clock_getres),
    SYM("clock_nanosleep",  duneos_clock_nanosleep),
    SYM_P("clock_settime",  duneos_clock_settime, DUNEOS_PERM_TIME),
    SYM("gettimeofday",     gettimeofday     ),
    SYM("usleep",           duneos_usleep    ),
    SYM("sleep",            duneos_sleep     ),
    SYM("nanosleep",        duneos_nanosleep ),
    SYM_P("settimeofday",   duneos_settimeofday, DUNEOS_PERM_TIME),

    /* ------------------------------------------------------------------ */
    /* String & memory utilities (pure — no I/O)                          */
    /* ------------------------------------------------------------------ */
    SYM("memcpy",   memcpy   ),
    SYM("memmove",  memmove  ),
    SYM("memset",   memset   ),
    SYM("memcmp",   memcmp   ),
    SYM("strlen",   strlen   ),
    SYM("strnlen",  strnlen  ),
    SYM("strcpy",   strcpy   ),
    SYM("strncpy",  strncpy  ),
    SYM("strlcpy",  strlcpy  ),
    SYM("strcat",   strcat   ),
    SYM("strncat",  strncat  ),
    SYM("strcmp",   strcmp   ),
    SYM("strncmp",  strncmp  ),
    SYM("strchr",   strchr   ),
    SYM("strrchr",  strrchr  ),
    SYM("strstr",   strstr   ),
    SYM("strtol",   strtol   ),
    SYM("strtoul",  strtoul  ),
    SYM("atoi",     atoi     ),
    SYM("sprintf",   sprintf   ),
    SYM("snprintf",  snprintf  ),
    SYM("vsnprintf", vsnprintf ),
    SYM("vsprintf",  vsprintf  ),
    SYM("sscanf",    sscanf    ),
    SYM("strerror",  strerror  ),
    SYM("__errno",   __errno   ),

    /* ------------------------------------------------------------------ */
    /* GCC runtime — 64-bit integer arithmetic (Xtensa has no hw 64-div)  */
    /* ------------------------------------------------------------------ */
    SYM("__divdi3",  __divdi3  ),
    SYM("__moddi3",  __moddi3  ),
    SYM("__udivdi3", __udivdi3 ),
    SYM("__umoddi3", __umoddi3 ),

#if defined(__riscv) && !defined(__riscv_atomic)
    /* ------------------------------------------------------------------ */
    /* GCC runtime — atomics on a RISC-V core without the A extension    */
    /* ------------------------------------------------------------------ */
    SYM("__atomic_exchange_1",          duneos_libcall___atomic_exchange_1),
    SYM("__atomic_compare_exchange_1",  duneos_libcall___atomic_compare_exchange_1),
    SYM("__atomic_fetch_add_1",         duneos_libcall___atomic_fetch_add_1),
    SYM("__atomic_add_fetch_1",         duneos_libcall___atomic_add_fetch_1),
    SYM("__atomic_fetch_sub_1",         duneos_libcall___atomic_fetch_sub_1),
    SYM("__atomic_sub_fetch_1",         duneos_libcall___atomic_sub_fetch_1),
    SYM("__atomic_fetch_and_1",         duneos_libcall___atomic_fetch_and_1),
    SYM("__atomic_and_fetch_1",         duneos_libcall___atomic_and_fetch_1),
    SYM("__atomic_fetch_or_1",          duneos_libcall___atomic_fetch_or_1),
    SYM("__atomic_or_fetch_1",          duneos_libcall___atomic_or_fetch_1),
    SYM("__atomic_fetch_xor_1",         duneos_libcall___atomic_fetch_xor_1),
    SYM("__atomic_xor_fetch_1",         duneos_libcall___atomic_xor_fetch_1),
    SYM("__atomic_fetch_nand_1",        duneos_libcall___atomic_fetch_nand_1),
    SYM("__atomic_nand_fetch_1",        duneos_libcall___atomic_nand_fetch_1),
    SYM("__atomic_exchange_2",          duneos_libcall___atomic_exchange_2),
    SYM("__atomic_compare_exchange_2",  duneos_libcall___atomic_compare_exchange_2),
    SYM("__atomic_fetch_add_2",         duneos_libcall___atomic_fetch_add_2),
    SYM("__atomic_add_fetch_2",         duneos_libcall___atomic_add_fetch_2),
    SYM("__atomic_fetch_sub_2",         duneos_libcall___atomic_fetch_sub_2),
    SYM("__atomic_sub_fetch_2",         duneos_libcall___atomic_sub_fetch_2),
    SYM("__atomic_fetch_and_2",         duneos_libcall___atomic_fetch_and_2),
    SYM("__atomic_and_fetch_2",         duneos_libcall___atomic_and_fetch_2),
    SYM("__atomic_fetch_or_2",          duneos_libcall___atomic_fetch_or_2),
    SYM("__atomic_or_fetch_2",          duneos_libcall___atomic_or_fetch_2),
    SYM("__atomic_fetch_xor_2",         duneos_libcall___atomic_fetch_xor_2),
    SYM("__atomic_xor_fetch_2",         duneos_libcall___atomic_xor_fetch_2),
    SYM("__atomic_fetch_nand_2",        duneos_libcall___atomic_fetch_nand_2),
    SYM("__atomic_nand_fetch_2",        duneos_libcall___atomic_nand_fetch_2),
    SYM("__atomic_exchange_4",          duneos_libcall___atomic_exchange_4),
    SYM("__atomic_compare_exchange_4",  duneos_libcall___atomic_compare_exchange_4),
    SYM("__atomic_fetch_add_4",         duneos_libcall___atomic_fetch_add_4),
    SYM("__atomic_add_fetch_4",         duneos_libcall___atomic_add_fetch_4),
    SYM("__atomic_fetch_sub_4",         duneos_libcall___atomic_fetch_sub_4),
    SYM("__atomic_sub_fetch_4",         duneos_libcall___atomic_sub_fetch_4),
    SYM("__atomic_fetch_and_4",         duneos_libcall___atomic_fetch_and_4),
    SYM("__atomic_and_fetch_4",         duneos_libcall___atomic_and_fetch_4),
    SYM("__atomic_fetch_or_4",          duneos_libcall___atomic_fetch_or_4),
    SYM("__atomic_or_fetch_4",          duneos_libcall___atomic_or_fetch_4),
    SYM("__atomic_fetch_xor_4",         duneos_libcall___atomic_fetch_xor_4),
    SYM("__atomic_xor_fetch_4",         duneos_libcall___atomic_xor_fetch_4),
    SYM("__atomic_fetch_nand_4",        duneos_libcall___atomic_fetch_nand_4),
    SYM("__atomic_nand_fetch_4",        duneos_libcall___atomic_nand_fetch_4),
    SYM("__atomic_test_and_set",        duneos_libcall___atomic_test_and_set),
#endif

    /* ------------------------------------------------------------------ */
    /* System                                                              */
    /* ------------------------------------------------------------------ */
    SYM("esp_restart",           duneos_sys_restart        ),
    SYM("esp_get_free_heap_size", duneos_sys_free_heap      ),
    SYM("duneos_meminfo",        duneos_meminfo            ),
    SYM("duneos_meminfo_exec_split", duneos_meminfo_exec_split),

#ifdef CONFIG_DUNEOS_DRV_USB_CDC
    /* SPEC-usb-01 — native-USB download-mode entry + one-shot USB-mode switch.
     * Absent on USB-Serial-JTAG boards (esptool auto-reset already works). */
    SYM("duneos_reboot_download",   duneos_reboot_download   ),
    SYM("duneos_usb_set_boot_mode", sec_usb_set_boot_mode ),
#endif

    /* ------------------------------------------------------------------ */
    /* DuneOS — lifecycle & IPC                                           */
    /* ------------------------------------------------------------------ */
    SYM("duneos_exit",                    duneos_exit                          ),
    SYM("duneos_run",                          duneos_supervisor_launch              ),
    SYM("duneos_supervisor_launch",            duneos_supervisor_launch              ),
    SYM("duneos_supervisor_running_count",     duneos_supervisor_running_count       ),
    SYM("duneos_supervisor_wait_for_completion", duneos_supervisor_wait_for_completion ),
    SYM("duneos_send",                         duneos_send                           ),
    SYM("duneos_recv",                         duneos_recv                           ),
    SYM("duneos_service_ready",                duneos_service_ready                  ),
    SYM("duneos_supervisor_list_slots",        duneos_supervisor_list_slots          ),
    SYM("duneos_supervisor_list_mem",          duneos_supervisor_list_mem            ),
    SYM("duneos_supervisor_chain",             duneos_supervisor_chain               ),
    SYM("duneos_vfs_list_mounts",              sec_vfs_list_mounts                   ),
    SYM("duneos_fs_info",                      sec_fs_info                           ),
    SYM("duneos_vfs_flash_available",          sec_vfs_flash_available               ),
    SYM("duneos_vfs_sd_available",             sec_vfs_sd_available                  ),
    SYM("duneos_supervisor_restart_by_name",   duneos_supervisor_restart_by_name     ),
    SYM("duneos_supervisor_stop_by_name",      duneos_supervisor_stop_by_name        ),
    SYM("duneos_supervisor_signal_pid",        duneos_supervisor_signal_pid          ),
    SYM("duneos_supervisor_start_by_name",     duneos_supervisor_start_by_name       ),
    SYM("duneos_wdt_reset",                    duneos_supervisor_wdt_reset           ),
    SYM("duneos_child_spawn",                  duneos_child_spawn                    ),
    SYM("duneos_child_spawn_piped",            duneos_child_spawn_piped              ),
    SYM("duneos_child_wait",                   duneos_child_wait                     ),
    SYM("duneos_child_wait_err",               duneos_child_wait_err                 ),
    SYM("duneos_child_stop",                   duneos_child_stop                     ),
    SYM("duneos_signal_register",              duneos_signal_register                ),
    SYM("kill",                                duneos_kill                           ),
    SYM("getpid",                              duneos_getpid                         ),
    SYM("getppid",                             duneos_getppid                        ),
    SYM("getentropy",                          duneos_getentropy                     ),
    SYM("waitpid",                             duneos_waitpid                        ),
    SYM("duneos_spawn",                        duneos_spawn                          ),
    SYM("pause",                               duneos_pause                          ),

    /* ------------------------------------------------------------------ */
    /* DuneOS — loader (for shell's `run` command)                        */
    /* ------------------------------------------------------------------ */
    SYM("duneos_loader_load",         sec_loader_load            ),
    SYM("duneos_loader_run",          duneos_loader_run          ),
    SYM("duneos_loader_run_captured", duneos_loader_run_captured ),
    SYM("duneos_loader_run_captured_streamed", duneos_loader_run_captured_streamed),
    SYM("duneos_loader_get_captured_exit_code", duneos_loader_get_captured_exit_code),
    SYM("duneos_loader_unload",       sec_loader_unload          ),
    SYM("duneos_loader_get_manifest", duneos_loader_get_manifest ),

#ifdef CONFIG_DUNEOS_DRV_WIFI
    /* ------------------------------------------------------------------ */
    /* WiFi STA — duneos_wifi_* wrappers                                  */
    /* ------------------------------------------------------------------ */
    SYM_P("duneos_wifi_init",            duneos_wifi_init,            DUNEOS_PERM_NET),
    SYM_P("duneos_wifi_sta_connect",     duneos_wifi_sta_connect,     DUNEOS_PERM_NET),
    SYM_P("duneos_wifi_sta_disconnect",  duneos_wifi_sta_disconnect,  DUNEOS_PERM_NET),
    SYM_P("duneos_wifi_scan",            duneos_wifi_scan,            DUNEOS_PERM_NET),
    SYM_P("duneos_wifi_survey",          duneos_wifi_survey,          DUNEOS_PERM_NET),
    SYM_P("duneos_wifi_ap_start",        duneos_wifi_ap_start,        DUNEOS_PERM_NET),
    SYM_P("duneos_wifi_ap_stop",         duneos_wifi_ap_stop,         DUNEOS_PERM_NET),
    SYM_P("duneos_wifi_ap_status",       duneos_wifi_ap_status,       DUNEOS_PERM_NET),
    SYM_P("duneos_wifi_ap_clients",      duneos_wifi_ap_clients,      DUNEOS_PERM_NET),
#endif /* CONFIG_DUNEOS_DRV_WIFI */

#ifdef CONFIG_DUNEOS_NET
    SYM_P("duneos_netif_wait_ip",        duneos_netif_wait_ip,        DUNEOS_PERM_NET),

    /* ------------------------------------------------------------------ */
    /* BSD sockets — lwIP POSIX layer                                     */
    /* Apps reference these as "socket", "connect", etc.  The lwip_       */
    /* prefix is the real link-time name in the ESP-IDF binary.           */
    /* ------------------------------------------------------------------ */
    SYM_P("bind",         duneos_sock_bind,    DUNEOS_PERM_NET),
    SYM_P("listen",       duneos_sock_listen,  DUNEOS_PERM_NET),
    SYM_P("accept",       duneos_accept,   DUNEOS_PERM_NET),
    SYM_P("connect",      duneos_sock_connect, DUNEOS_PERM_NET),
    SYM_P("send",         duneos_sock_send,    DUNEOS_PERM_NET),
    SYM_P("recv",         duneos_sock_recv,    DUNEOS_PERM_NET),
    SYM_P("sendto",       duneos_sock_sendto,  DUNEOS_PERM_NET),
    SYM_P("recvfrom",     duneos_sock_recvfrom, DUNEOS_PERM_NET),
    SYM_P("setsockopt",   duneos_sock_setsockopt, DUNEOS_PERM_NET),
    SYM_P("getsockopt",   duneos_sock_getsockopt, DUNEOS_PERM_NET),
    SYM_P("shutdown",     duneos_sock_shutdown, DUNEOS_PERM_NET),
    SYM_P("getaddrinfo",  duneos_sock_getaddrinfo, DUNEOS_PERM_NET),
    SYM_P("freeaddrinfo", duneos_sock_freeaddrinfo, DUNEOS_PERM_NET),
    SYM_P("getsockname",  duneos_sock_getsockname, DUNEOS_PERM_NET),
    SYM_P("getpeername",  duneos_sock_getpeername, DUNEOS_PERM_NET),
    SYM_P("sendmsg",      duneos_sock_sendmsg,     DUNEOS_PERM_NET),
    SYM_P("recvmsg",      duneos_sock_recvmsg,     DUNEOS_PERM_NET),
    SYM_P("inet_addr",    ipaddr_addr,      DUNEOS_PERM_NET),
    SYM_P("inet_ntoa_r",  ip4addr_ntoa_r,  DUNEOS_PERM_NET),
    SYM_P("inet_ntop",    lwip_inet_ntop,  DUNEOS_PERM_NET),
    SYM_P("inet_pton",    lwip_inet_pton,  DUNEOS_PERM_NET),
#endif /* CONFIG_DUNEOS_NET */

    /* Net info getters — always exported (real driver when present, else an
     * -ENODEV stub above) so net tools resolve their symbols and load on any
     * board, then report the interface down instead of failing to start. */
    SYM_P("duneos_wifi_get_info",        duneos_wifi_get_info,        DUNEOS_PERM_NET),
    SYM_P("duneos_eth_get_info",         duneos_eth_get_info,         DUNEOS_PERM_NET),

    /* Always exported: on a board without the network layer it answers
     * -1/EAFNOSUPPORT, so ifconfig loads there and lists nothing. */
    SYM_P("socket",       duneos_socket,   DUNEOS_PERM_NET),

    /* Interface enumeration (ADR 079) — always exported, an empty list when the
     * board has no network layer, so ifconfig loads everywhere. */
    SYM_P("getifaddrs",                  duneos_getifaddrs,           DUNEOS_PERM_NET),
    SYM_P("freeifaddrs",                 duneos_freeifaddrs,          DUNEOS_PERM_NET),
    SYM_P("if_nametoindex",              duneos_if_nametoindex,       DUNEOS_PERM_NET),
    SYM_P("if_indextoname",              duneos_if_indextoname,       DUNEOS_PERM_NET),

    /* Sentinel */
    { NULL, NULL, 0 },
};

const duneos_symbol_t *duneos_symbol_table_get(void)
{
    return s_symbol_table;
}

