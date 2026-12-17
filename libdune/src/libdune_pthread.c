/*
 * libdune — pthread attributes, cancellation and equality (POSIX-03).
 *
 * Pure bookkeeping on the attribute structs, so it runs inside the app. The
 * structs are the ones ESP-IDF's pthread_create, pthread_mutex_init and
 * pthread_cond_init read; tools/dbt/libc_layout.json holds the offsets of the
 * fields written here.
 */

#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <string.h>
#include <time.h>

/* CONFIG_PTHREAD_TASK_STACK_SIZE_DEFAULT and CONFIG_PTHREAD_STACK_MIN, which
 * sdkconfig.defaults leaves at ESP-IDF's values. */
#define DUNEOS_PTHREAD_STACK_DEFAULT 3072u
#define DUNEOS_PTHREAD_STACK_MIN     768u

#define CANCEL_STATE_SHIFT 0
#define CANCEL_TYPE_SHIFT  1

extern unsigned duneos_key_cancel_bits(void);
extern int      duneos_key_cancel_set(unsigned bits);

int pthread_attr_init(pthread_attr_t *attr)
{
    if (!attr) return EINVAL;
    memset(attr, 0, sizeof(*attr));
    attr->is_initialized = 1;
    attr->stacksize      = DUNEOS_PTHREAD_STACK_DEFAULT;
    attr->detachstate    = PTHREAD_CREATE_JOINABLE;
    return 0;
}

int pthread_attr_destroy(pthread_attr_t *attr)
{
    if (!attr) return EINVAL;
    attr->is_initialized = 0;
    return 0;
}

int pthread_attr_getstacksize(const pthread_attr_t *attr, size_t *stacksize)
{
    if (!attr || !stacksize) return EINVAL;
    *stacksize = (size_t)attr->stacksize;
    return 0;
}

int pthread_attr_setstacksize(pthread_attr_t *attr, size_t stacksize)
{
    if (!attr || stacksize < DUNEOS_PTHREAD_STACK_MIN || stacksize > INT_MAX)
        return EINVAL;
    attr->stacksize = (int)stacksize;
    return 0;
}

int pthread_attr_getdetachstate(const pthread_attr_t *attr, int *detachstate)
{
    if (!attr || !detachstate) return EINVAL;
    *detachstate = attr->detachstate;
    return 0;
}

int pthread_attr_setdetachstate(pthread_attr_t *attr, int detachstate)
{
    if (!attr) return EINVAL;
    if (detachstate != PTHREAD_CREATE_DETACHED &&
        detachstate != PTHREAD_CREATE_JOINABLE)
        return EINVAL;
    attr->detachstate = detachstate;
    return 0;
}

int pthread_mutexattr_init(pthread_mutexattr_t *attr)
{
    if (!attr) return EINVAL;
    memset(attr, 0, sizeof(*attr));
    attr->is_initialized = 1;
    attr->type           = PTHREAD_MUTEX_NORMAL;
    return 0;
}

int pthread_mutexattr_destroy(pthread_mutexattr_t *attr)
{
    if (!attr) return EINVAL;
    attr->is_initialized = 0;
    return 0;
}

int pthread_mutexattr_gettype(const pthread_mutexattr_t *attr, int *type)
{
    if (!attr || !type) return EINVAL;
    *type = attr->type;
    return 0;
}

int pthread_mutexattr_settype(pthread_mutexattr_t *attr, int type)
{
    if (!attr) return EINVAL;
    if (type == PTHREAD_MUTEX_DEFAULT) type = PTHREAD_MUTEX_NORMAL;
    if (type != PTHREAD_MUTEX_NORMAL && type != PTHREAD_MUTEX_RECURSIVE &&
        type != PTHREAD_MUTEX_ERRORCHECK)
        return EINVAL;
    attr->type = type;
    return 0;
}

int pthread_condattr_init(pthread_condattr_t *attr)
{
    if (!attr) return EINVAL;
    memset(attr, 0, sizeof(*attr));
    attr->is_initialized = 1;
    attr->clock          = CLOCK_REALTIME;
    return 0;
}

int pthread_condattr_destroy(pthread_condattr_t *attr)
{
    if (!attr) return EINVAL;
    attr->is_initialized = 0;
    return 0;
}

int pthread_condattr_getclock(const pthread_condattr_t *attr, clockid_t *clock_id)
{
    if (!attr || !clock_id) return EINVAL;
    *clock_id = (clockid_t)attr->clock;
    return 0;
}

/* The two clocks a wait can be measured against (the kernel's cond refuses
 * any other when the cond is created). */
int pthread_condattr_setclock(pthread_condattr_t *attr, clockid_t clock_id)
{
    if (!attr) return EINVAL;
    if (clock_id != CLOCK_REALTIME && clock_id != CLOCK_MONOTONIC) return EINVAL;
    attr->clock = clock_id;
    return 0;
}

int pthread_rwlockattr_init(pthread_rwlockattr_t *attr)
{
    if (!attr) return EINVAL;
    memset(attr, 0, sizeof(*attr));
    attr->is_initialized = 1;
    return 0;
}

int pthread_rwlockattr_destroy(pthread_rwlockattr_t *attr)
{
    if (!attr) return EINVAL;
    attr->is_initialized = 0;
    return 0;
}

int pthread_equal(pthread_t a, pthread_t b)
{
    return a == b;
}

/* Cancellation is refused: nothing is ever pending, so the state and type a
 * thread sets are kept and reported and testcancel has nothing to act on. */
int pthread_cancel(pthread_t thread)
{
    (void)thread;
    return ENOSYS;
}

int pthread_setcancelstate(int state, int *oldstate)
{
    if (state != PTHREAD_CANCEL_ENABLE && state != PTHREAD_CANCEL_DISABLE)
        return EINVAL;
    unsigned bits = duneos_key_cancel_bits();
    if (oldstate) *oldstate = (int)((bits >> CANCEL_STATE_SHIFT) & 1u);
    bits = (bits & ~(1u << CANCEL_STATE_SHIFT)) | ((unsigned)state << CANCEL_STATE_SHIFT);
    return duneos_key_cancel_set(bits);
}

int pthread_setcanceltype(int type, int *oldtype)
{
    if (type != PTHREAD_CANCEL_DEFERRED && type != PTHREAD_CANCEL_ASYNCHRONOUS)
        return EINVAL;
    unsigned bits = duneos_key_cancel_bits();
    if (oldtype) *oldtype = (int)((bits >> CANCEL_TYPE_SHIFT) & 1u);
    bits = (bits & ~(1u << CANCEL_TYPE_SHIFT)) | ((unsigned)type << CANCEL_TYPE_SHIFT);
    return duneos_key_cancel_set(bits);
}

void pthread_testcancel(void)
{
}
