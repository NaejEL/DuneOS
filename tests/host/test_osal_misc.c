/*
 * test_osal_misc.c — the OSAL calls a vendor blob's adapter needs besides event
 * groups and the microsecond timer (WIFI-BLOB-02, AC8): recursive mutexes, queue
 * send-to-front, the per-task semaphore, the in-ISR query, tick conversion and
 * the maximum priority, on the host backend.
 */
#include <errno.h>
#include <pthread.h>
#include <stdint.h>

#include "duneos/osal.h"
#include "tassert.h"

static void test_rmutex_recursion_and_timeout(void)
{
    osal_rmutex_t m = osal_rmutex_create();
    CHECK(m != NULL);

    CHECK_INT(osal_rmutex_lock(m, OSAL_WAIT_FOREVER), 0);
    CHECK_INT(osal_rmutex_lock(m, 0), 0);
    CHECK_INT(osal_rmutex_lock(m, 10), 0);
    CHECK_INT(osal_rmutex_unlock(m), 0);
    CHECK_INT(osal_rmutex_unlock(m), 0);
    CHECK_INT(osal_rmutex_unlock(m), 0);
    CHECK_INT(osal_rmutex_unlock(m), -EPERM);

    CHECK_INT(osal_rmutex_lock(NULL, 0), -EINVAL);
    CHECK_INT(osal_rmutex_unlock(NULL), -EINVAL);
    osal_rmutex_destroy(m);
    osal_rmutex_destroy(NULL);
}

static osal_rmutex_t g_rm;
static int           g_rm_rc;

static void *rm_contender(void *arg)
{
    (void)arg;
    g_rm_rc = osal_rmutex_lock(g_rm, 30);
    return NULL;
}

static void test_rmutex_held_by_another_thread_times_out(void)
{
    g_rm = osal_rmutex_create();
    CHECK_INT(osal_rmutex_lock(g_rm, 0), 0);

    pthread_t th;
    CHECK_INT(pthread_create(&th, NULL, rm_contender, NULL), 0);
    CHECK_INT(pthread_join(th, NULL), 0);
    CHECK_INT(g_rm_rc, -ETIMEDOUT);

    CHECK_INT(osal_rmutex_unlock(g_rm), 0);
    osal_rmutex_destroy(g_rm);
}

static void test_queue_send_front_jumps_the_line(void)
{
    osal_queue_t q = osal_queue_create(3, sizeof(int));
    int a = 1, b = 2, c = 3, got = 0;
    CHECK(q != NULL);

    CHECK_INT(osal_queue_send(q, &a, 0), 0);
    CHECK_INT(osal_queue_send(q, &b, 0), 0);
    CHECK_INT(osal_queue_send_front(q, &c, 0), 0);

    CHECK_INT(osal_queue_receive(q, &got, 0), 0);
    CHECK_INT(got, 3);
    CHECK_INT(osal_queue_receive(q, &got, 0), 0);
    CHECK_INT(got, 1);
    CHECK_INT(osal_queue_receive(q, &got, 0), 0);
    CHECK_INT(got, 2);
    CHECK_INT(osal_queue_receive(q, &got, 0), -ETIMEDOUT);

    osal_queue_destroy(q);
}

static void test_queue_send_front_full_and_guards(void)
{
    osal_queue_t q = osal_queue_create(1, sizeof(int));
    int v = 5;

    CHECK_INT(osal_queue_send_front(q, &v, 0), 0);
    CHECK_INT(osal_queue_send_front(q, &v, 10), -ETIMEDOUT);
    CHECK_INT(osal_queue_send_front(NULL, &v, 0), -EINVAL);
    CHECK_INT(osal_queue_send_front(q, NULL, 0), -EINVAL);

    osal_queue_destroy(q);
}

static osal_sem_t g_other_sem;

static void *sem_fetcher(void *arg)
{
    (void)arg;
    g_other_sem = osal_task_sem();
    return NULL;
}

static void test_task_sem_is_per_task_and_stable(void)
{
    osal_sem_t mine = osal_task_sem();
    CHECK(mine != NULL);
    CHECK(osal_task_sem() == mine);

    pthread_t th;
    CHECK_INT(pthread_create(&th, NULL, sem_fetcher, NULL), 0);
    CHECK_INT(pthread_join(th, NULL), 0);
    CHECK(g_other_sem != NULL);
    CHECK(g_other_sem != mine);

    CHECK_INT(osal_sem_give(mine), 0);
    CHECK_INT(osal_sem_take(mine, 0), 0);
}

static void test_scheduler_facts(void)
{
    CHECK(!osal_in_isr());
    CHECK(osal_max_priority() > 0);
    CHECK(osal_max_priority() <= 255);

    CHECK_INT(osal_ms_to_ticks(0), 0);
    CHECK_INT(osal_ms_to_ticks(250), 250);
    CHECK_INT(osal_ticks_to_ms(osal_ms_to_ticks(1234)), 1234);
    CHECK_INT(osal_ms_to_ticks(OSAL_WAIT_FOREVER), OSAL_WAIT_FOREVER);
    CHECK_INT(osal_ticks_to_ms(OSAL_WAIT_FOREVER), OSAL_WAIT_FOREVER);
}

int main(void)
{
    test_rmutex_recursion_and_timeout();
    test_rmutex_held_by_another_thread_times_out();
    test_queue_send_front_jumps_the_line();
    test_queue_send_front_full_and_guards();
    test_task_sem_is_per_task_and_stable();
    test_scheduler_facts();
    return t_report("test_osal_misc");
}
