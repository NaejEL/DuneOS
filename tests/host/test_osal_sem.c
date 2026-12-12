/*
 * test_osal_sem.c — the host OSAL counting semaphore (OSAL-S4, AC7).
 *
 * Exercises osal_sem_* from osal_pthread.c without ESP-IDF: initial count is
 * honored, take blocks until a give arrives, and N gives allow exactly N takes.
 * All waits are bounded (OSAL_WAIT_FOREVER only where a give is guaranteed to
 * land first), so the suite is deterministic and cannot hang.
 */
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <time.h>

#include "duneos/osal.h"
#include "tassert.h"

/* (a) initial count honored: a counting sem seeded with K yields K takes, then
 * the next take with a short timeout fails with -ETIMEDOUT. */
static void test_initial_count_honored(void)
{
    osal_sem_t s = osal_sem_create_counting(4, 3);
    CHECK(s != NULL);

    CHECK_INT(osal_sem_take(s, 0), 0);
    CHECK_INT(osal_sem_take(s, 0), 0);
    CHECK_INT(osal_sem_take(s, 0), 0);
    CHECK_INT(osal_sem_take(s, 0), -ETIMEDOUT);

    osal_sem_destroy(s);
}

/* (a) a binary semaphore is created empty (count 0, max 1). */
static void test_binary_starts_empty(void)
{
    osal_sem_t s = osal_sem_create_binary();
    CHECK(s != NULL);

    CHECK_INT(osal_sem_take(s, 0), -ETIMEDOUT);
    CHECK_INT(osal_sem_give(s), 0);
    CHECK_INT(osal_sem_take(s, 0), 0);

    osal_sem_destroy(s);
}

/* give past max_count reports -EOVERFLOW and does not raise the count. */
static void test_give_saturates_at_max(void)
{
    osal_sem_t s = osal_sem_create_counting(2, 2);
    CHECK(s != NULL);

    CHECK_INT(osal_sem_give(s), -EOVERFLOW);
    CHECK_INT(osal_sem_take(s, 0), 0);
    CHECK_INT(osal_sem_take(s, 0), 0);
    CHECK_INT(osal_sem_take(s, 0), -ETIMEDOUT);

    osal_sem_destroy(s);
}

/* (b) take blocks until give: a taker thread parks on an empty sem with an
 * effectively-unbounded-but-bounded timeout; the main thread gives after a
 * short sleep and the taker returns 0. */
static osal_sem_t g_block_sem;
static int        g_block_rc = 123;

static void *blocking_taker(void *arg)
{
    (void)arg;
    g_block_rc = osal_sem_take(g_block_sem, 5000 /* ms, generous upper bound */);
    return NULL;
}

static void test_take_blocks_until_give(void)
{
    g_block_sem = osal_sem_create_counting(1, 0);
    CHECK(g_block_sem != NULL);

    pthread_t th;
    CHECK_INT(pthread_create(&th, NULL, blocking_taker, NULL), 0);

    struct timespec nap = { .tv_sec = 0, .tv_nsec = 20 * 1000000L };
    nanosleep(&nap, NULL);

    CHECK_INT(osal_sem_give(g_block_sem), 0);
    CHECK_INT(pthread_join(th, NULL), 0);
    CHECK_INT(g_block_rc, 0);

    osal_sem_destroy(g_block_sem);
}

/* (c) N gives allow exactly N takes across a producer/consumer pair. */
#define N_ITEMS 200

static osal_sem_t g_n_sem;
static int        g_n_taken;

static void *n_consumer(void *arg)
{
    (void)arg;
    for (int i = 0; i < N_ITEMS; i++) {
        if (osal_sem_take(g_n_sem, 5000) != 0) {
            break;
        }
        g_n_taken++;
    }
    return NULL;
}

static void test_n_gives_allow_n_takes(void)
{
    g_n_sem   = osal_sem_create_counting(N_ITEMS, 0);
    g_n_taken = 0;
    CHECK(g_n_sem != NULL);

    pthread_t th;
    CHECK_INT(pthread_create(&th, NULL, n_consumer, NULL), 0);

    for (int i = 0; i < N_ITEMS; i++) {
        CHECK_INT(osal_sem_give(g_n_sem), 0);
    }
    CHECK_INT(pthread_join(th, NULL), 0);
    CHECK_INT(g_n_taken, N_ITEMS);

    /* every token consumed: the sem is empty again. */
    CHECK_INT(osal_sem_take(g_n_sem, 0), -ETIMEDOUT);

    osal_sem_destroy(g_n_sem);
}

/* NULL and bad-argument guards (ADR 001 -errno). */
static void test_guards(void)
{
    CHECK_INT(osal_sem_take(NULL, 0), -EINVAL);
    CHECK_INT(osal_sem_give(NULL), -EINVAL);
    CHECK(osal_sem_create_counting(0, 0) == NULL);
    CHECK(osal_sem_create_counting(2, 3) == NULL);
}

int main(void)
{
    test_initial_count_honored();
    test_binary_starts_empty();
    test_give_saturates_at_max();
    test_take_blocks_until_give();
    test_n_gives_allow_n_takes();
    test_guards();
    return t_report("test_osal_sem");
}
