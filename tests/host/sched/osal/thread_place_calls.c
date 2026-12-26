/* Compiled with posix_rename.h before it: the shipped pthread.c, called as the supervisor calls it. */
#include "../../../../kernel/duneos_posix/src/pthread.c"

#include "thread_place_calls.h"

uint32_t posix_ms_until(const struct timespec *abstime)
{
    (void)abstime;
    return 0;
}

static void *where(void *arg)
{
    place_seen_t *s = arg;
    const dsched_task_t *t = osal_task_current();
    s->level = t->base;
    s->home = t->home;
    s->core = osal_core_id();
    for (int i = 0; i < 20; i++) {
        osal_delay_ms(1);
        if (osal_core_id() != s->core) s->moved = 1;
    }
    __atomic_store_n(&s->done, 1, __ATOMIC_RELEASE);
    return NULL;
}

/* Detached: a handle is 32 bits, the host's pointers are not, so nothing here may look one up. */
int place_default(place_seen_t *seen)
{
    *seen = (place_seen_t){ 0 };
    pthread_attr_t a = { .detachstate = PTHREAD_CREATE_DETACHED, .stacksize = 65536 };
    pthread_t t;
    int rc = pthread_create(&t, &a, where, seen);
    while (rc == 0 && !__atomic_load_n(&seen->done, __ATOMIC_ACQUIRE)) osal_delay_ms(1);
    return rc;
}

int place_run(int prio, int core, place_seen_t *seen)
{
    int rc = osal_thread_place_next(prio, core);
    if (rc != 0) return rc;
    rc = place_default(seen);
    osal_thread_place_clear();
    return rc;
}
