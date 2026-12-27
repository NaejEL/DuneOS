/*
 * libc.c — what the C library asks of a system: its locks, which ESP-IDF code borrows too (sys/lock.h), on the
 * scheduler's mutexes, its sleep, and the 64-bit atomics this processor lacks. A lock is made at its first use when
 * nobody initialised it; before the first task, none is taken.
 */
#include "rtos_internal.h"

#include <stdlib.h>
#include <sys/lock.h>
#include <unistd.h>

#include "esp_rom_sys.h"

/* The one static lock PicoLibc wants; its storage is esp_libc's. */
extern struct __lock __lock___libc_recursive_mutex;
_Static_assert(sizeof(struct __lock) >= sizeof(dsched_mutex_t), "a lock does not fit the C library's storage");

static dsched_mutex_t *mutex_of(_lock_t *lock, bool recursive)
{
    dsched_mutex_t *m = (dsched_mutex_t *)__atomic_load_n(lock, __ATOMIC_ACQUIRE);
    if (m == NULL) {
        dsched_mutex_t *fresh = pvPortMalloc(sizeof *fresh);
        if (fresh == NULL) {
            abort();
        }
        dsched_mutex_init(fresh, recursive);
        _lock_t seen = NULL;
        if (__atomic_compare_exchange_n(lock, &seen, (_lock_t)fresh, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            m = fresh;
        } else {
            vPortFree(fresh);
            m = (dsched_mutex_t *)seen;
        }
    }
    return m;
}

/* In a handler, or with interrupts masked, a lock is taken at once or not at all; one that must wait there is a bug of
 * the caller, and a recursive one makes no sense. */
static int take(_lock_t *lock, bool recursive, bool wait)
{
    if (rtos_before_tasks()) {
        return 0;
    }
    const bool now = !xPortCanYield();
    if (now && recursive) {
        abort();
    }
    int r = dsched_mutex_lock(mutex_of(lock, recursive), wait && !now ? DSCHED_FOREVER : 0);
    if (r != 0 && wait) {
        abort();
    }
    return r == 0 ? 0 : -1;
}

static void give(_lock_t *lock)
{
    if (!rtos_before_tasks() && *lock != NULL) {
        dsched_mutex_unlock((dsched_mutex_t *)*lock);
    }
}

static void init(_lock_t *lock, bool recursive)
{
    *lock = NULL;
    (void)mutex_of(lock, recursive);
}

void __wrap__lock_init(_lock_t *l)                  { init(l, false); }
void __wrap__lock_init_recursive(_lock_t *l)        { init(l, true); }
void __wrap__lock_acquire(_lock_t *l)               { (void)take(l, false, true); }
void __wrap__lock_acquire_recursive(_lock_t *l)     { (void)take(l, true, true); }
int  __wrap__lock_try_acquire(_lock_t *l)           { return take(l, false, false); }
int  __wrap__lock_try_acquire_recursive(_lock_t *l) { return take(l, true, false); }
void __wrap__lock_release(_lock_t *l)               { give(l); }
void __wrap__lock_release_recursive(_lock_t *l)     { give(l); }

void __wrap__lock_close(_lock_t *l)
{
    if (*l != NULL) {
        dsched_mutex_deinit((dsched_mutex_t *)*l);
        vPortFree(*l);
        *l = NULL;
    }
}

void __wrap__lock_close_recursive(_lock_t *l)       { __wrap__lock_close(l); }

/* The C library's own names for the same locks, by value. */
void __wrap___retarget_lock_init(_LOCK_T *l)                 { init(l, false); }
void __wrap___retarget_lock_init_recursive(_LOCK_T *l)       { init(l, true); }
void __wrap___retarget_lock_close(_LOCK_T l)                 { __wrap__lock_close(&l); }
void __wrap___retarget_lock_close_recursive(_LOCK_T l)       { __wrap__lock_close(&l); }
void __wrap___retarget_lock_acquire(_LOCK_T l)               { (void)take(&l, false, true); }
void __wrap___retarget_lock_acquire_recursive(_LOCK_T l)     { (void)take(&l, true, true); }
int  __wrap___retarget_lock_try_acquire(_LOCK_T l)           { return take(&l, false, false); }
int  __wrap___retarget_lock_try_acquire_recursive(_LOCK_T l) { return take(&l, true, false); }
void __wrap___retarget_lock_release(_LOCK_T l)               { give(&l); }
void __wrap___retarget_lock_release_recursive(_LOCK_T l)     { give(&l); }

void __wrap_esp_libc_locks_init(void)
{
    dsched_mutex_init((dsched_mutex_t *)&__lock___libc_recursive_mutex, true);
}

int __wrap_usleep(useconds_t us)
{
    if (rtos_before_tasks() || !xPortCanYield()) {
        esp_rom_delay_us(us);
    } else {
        dsched_sleep_us(us);
    }
    return 0;
}

/* --- 64-bit atomics --------------------------------------------------------------------------- *
 * The compiler calls them by these names. Those of ESP-IDF that nothing in the images uses are not here. */

static osal_spinlock_t s_atomic = OSAL_SPINLOCK_INIT;

#define ATOMIC_8(name, change)                                                                  \
    uint64_t IRAM_ATTR __wrap___atomic_##name##_8(volatile void *at, uint64_t v, int order)      \
    {                                                                                           \
        (void)order;                                                                            \
        osal_critical_enter(&s_atomic);                                                         \
        const uint64_t was = *(volatile uint64_t *)at;                                          \
        *(volatile uint64_t *)at = was change v;                                                \
        osal_critical_exit(&s_atomic);                                                          \
        return was;                                                                             \
    }

ATOMIC_8(fetch_or, |)
ATOMIC_8(fetch_and, &)

uint64_t IRAM_ATTR __wrap___atomic_load_8(const volatile void *at, int order)
{
    (void)order;
    osal_critical_enter(&s_atomic);
    const uint64_t v = *(const volatile uint64_t *)at;
    osal_critical_exit(&s_atomic);
    return v;
}
