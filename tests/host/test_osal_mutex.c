/*
 * test_osal_mutex.c — the host OSAL mutex (OSAL-S4, AC7).
 *
 * Exercises osal_mutex_* from osal_pthread.c without ESP-IDF: a counter
 * incremented by many threads under the mutex shows no lost updates, and
 * trylock reports contention. The contended section is kept tiny and the
 * iteration count bounded, so the suite is deterministic and cannot hang.
 */
#include <errno.h>
#include <pthread.h>
#include <stdint.h>

#include "duneos/osal.h"
#include "tassert.h"

#define N_THREADS   8
#define N_INCR      50000

static osal_mutex_t g_mtx;
static long         g_counter;

static void *hammer(void *arg)
{
    (void)arg;
    for (int i = 0; i < N_INCR; i++) {
        osal_mutex_lock(g_mtx);
        /* non-atomic RMW: a lost update here would be visible in the total. */
        g_counter++;
        osal_mutex_unlock(g_mtx);
    }
    return NULL;
}

/* mutual exclusion: N threads × M increments under the lock sum to exactly
 * N*M with no lost updates. */
static void test_no_lost_updates(void)
{
    g_mtx = osal_mutex_create();
    CHECK(g_mtx != NULL);
    g_counter = 0;

    pthread_t th[N_THREADS];
    for (int i = 0; i < N_THREADS; i++) {
        CHECK_INT(pthread_create(&th[i], NULL, hammer, NULL), 0);
    }
    for (int i = 0; i < N_THREADS; i++) {
        CHECK_INT(pthread_join(th[i], NULL), 0);
    }

    CHECK_INT(g_counter, (long)N_THREADS * N_INCR);

    osal_mutex_destroy(g_mtx);
}

/* trylock semantics: a second thread's trylock fails while the main thread
 * holds the lock, and succeeds once it is released. */
static osal_mutex_t g_tl_mtx;
static int          g_tl_held_rc;   /* trylock result while held */
static int          g_tl_free_rc;   /* trylock result once released */

static pthread_mutex_t g_step_m   = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  g_step_cv  = PTHREAD_COND_INITIALIZER;
static int             g_step;      /* 0=start, 1=held, 2=probed, 3=released */

static void step_set(int v)
{
    pthread_mutex_lock(&g_step_m);
    g_step = v;
    pthread_cond_broadcast(&g_step_cv);
    pthread_mutex_unlock(&g_step_m);
}

static void step_wait(int v)
{
    pthread_mutex_lock(&g_step_m);
    while (g_step < v) {
        pthread_cond_wait(&g_step_cv, &g_step_m);
    }
    pthread_mutex_unlock(&g_step_m);
}

static void *trylock_probe(void *arg)
{
    (void)arg;
    step_wait(1);                       /* wait until main holds the lock */
    g_tl_held_rc = osal_mutex_trylock(g_tl_mtx);
    if (g_tl_held_rc == 0) {
        osal_mutex_unlock(g_tl_mtx);    /* should not happen; keep state sane */
    }
    step_set(2);                        /* tell main the held-probe is done */

    step_wait(3);                       /* wait until main releases the lock */
    g_tl_free_rc = osal_mutex_trylock(g_tl_mtx);
    if (g_tl_free_rc == 0) {
        osal_mutex_unlock(g_tl_mtx);
    }
    return NULL;
}

static void test_trylock(void)
{
    g_tl_mtx = osal_mutex_create();
    CHECK(g_tl_mtx != NULL);
    g_tl_held_rc = 999;
    g_tl_free_rc = 999;
    g_step = 0;

    pthread_t th;
    CHECK_INT(pthread_create(&th, NULL, trylock_probe, NULL), 0);

    CHECK_INT(osal_mutex_lock(g_tl_mtx), 0);
    step_set(1);                        /* lock is held; let the probe try */
    step_wait(2);                       /* probe attempted under contention */
    CHECK_INT(g_tl_held_rc, -EBUSY);    /* trylock failed while held */

    CHECK_INT(osal_mutex_unlock(g_tl_mtx), 0);
    step_set(3);                        /* lock released; let the probe retry */
    CHECK_INT(pthread_join(th, NULL), 0);
    CHECK_INT(g_tl_free_rc, 0);         /* trylock succeeded once free */

    osal_mutex_destroy(g_tl_mtx);
}

/* NULL guards (ADR 001 -errno). */
static void test_guards(void)
{
    CHECK_INT(osal_mutex_lock(NULL), -EINVAL);
    CHECK_INT(osal_mutex_trylock(NULL), -EINVAL);
    CHECK_INT(osal_mutex_unlock(NULL), -EINVAL);
}

int main(void)
{
    test_no_lost_updates();
    test_trylock();
    test_guards();
    return t_report("test_osal_mutex");
}
