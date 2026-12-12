/*
 * test_osal_queue.c — the host OSAL bounded FIFO (OSAL-S4, AC7).
 *
 * Exercises osal_queue_* from osal_pthread.c without ESP-IDF: FIFO ordering,
 * cross-thread send-then-receive, and the documented full-queue contract
 * (send returns -ETIMEDOUT when the queue is full and the timeout lapses;
 * blocks until a receive frees a slot when told to wait). All waits are
 * bounded, so the suite is deterministic and cannot hang.
 */
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <time.h>

#include "duneos/osal.h"
#include "tassert.h"

/* (a) FIFO order: items come out in the order they went in. */
static void test_fifo_order(void)
{
    osal_queue_t q = osal_queue_create(8, sizeof(uint32_t));
    CHECK(q != NULL);

    for (uint32_t i = 0; i < 8; i++) {
        CHECK_INT(osal_queue_send(q, &i, 0), 0);
    }
    for (uint32_t i = 0; i < 8; i++) {
        uint32_t got = 0xFFFFFFFFu;
        CHECK_INT(osal_queue_receive(q, &got, 0), 0);
        CHECK_INT(got, i);
    }
    /* drained: a receive with a short timeout fails. */
    uint32_t spare = 0;
    CHECK_INT(osal_queue_receive(q, &spare, 0), -ETIMEDOUT);

    osal_queue_destroy(q);
}

/* full-queue, no wait: send on a full queue with timeout 0 returns -ETIMEDOUT
 * and does not overwrite or grow the queue. */
static void test_full_no_wait(void)
{
    osal_queue_t q = osal_queue_create(2, sizeof(int));
    CHECK(q != NULL);

    int a = 10, b = 20, c = 30;
    CHECK_INT(osal_queue_send(q, &a, 0), 0);
    CHECK_INT(osal_queue_send(q, &b, 0), 0);
    CHECK_INT(osal_queue_send(q, &c, 0), -ETIMEDOUT);

    int got = 0;
    CHECK_INT(osal_queue_receive(q, &got, 0), 0);
    CHECK_INT(got, 10);
    CHECK_INT(osal_queue_receive(q, &got, 0), 0);
    CHECK_INT(got, 20);

    osal_queue_destroy(q);
}

/* (b) receive after send across threads: a receiver parks on an empty queue;
 * the main thread sends and the receiver wakes with the value. */
static osal_queue_t g_cross_q;
static int          g_cross_val;
static int          g_cross_rc = 123;

static void *cross_receiver(void *arg)
{
    (void)arg;
    g_cross_rc = osal_queue_receive(g_cross_q, &g_cross_val, 5000);
    return NULL;
}

static void test_receive_after_send_cross_thread(void)
{
    g_cross_q  = osal_queue_create(1, sizeof(int));
    g_cross_rc = 123;
    g_cross_val = 0;
    CHECK(g_cross_q != NULL);

    pthread_t th;
    CHECK_INT(pthread_create(&th, NULL, cross_receiver, NULL), 0);

    struct timespec nap = { .tv_sec = 0, .tv_nsec = 20 * 1000000L };
    nanosleep(&nap, NULL);

    int payload = 0xBEEF;
    CHECK_INT(osal_queue_send(g_cross_q, &payload, 0), 0);
    CHECK_INT(pthread_join(th, NULL), 0);
    CHECK_INT(g_cross_rc, 0);
    CHECK_INT(g_cross_val, 0xBEEF);

    osal_queue_destroy(g_cross_q);
}

/* full-queue, blocking: a sender fills a depth-1 queue then blocks on the
 * third send; the main thread drains and the sender completes in FIFO order. */
#define PROD_N 500

static osal_queue_t g_prod_q;
static int          g_prod_sends_ok;

static void *producer(void *arg)
{
    (void)arg;
    for (int i = 0; i < PROD_N; i++) {
        if (osal_queue_send(g_prod_q, &i, 5000) != 0) {
            break;
        }
        g_prod_sends_ok++;
    }
    return NULL;
}

static void test_blocking_send_drains_in_order(void)
{
    g_prod_q        = osal_queue_create(4, sizeof(int));
    g_prod_sends_ok = 0;
    CHECK(g_prod_q != NULL);

    pthread_t th;
    CHECK_INT(pthread_create(&th, NULL, producer, NULL), 0);

    for (int i = 0; i < PROD_N; i++) {
        int got = -1;
        CHECK_INT(osal_queue_receive(g_prod_q, &got, 5000), 0);
        CHECK_INT(got, i);
    }
    CHECK_INT(pthread_join(th, NULL), 0);
    CHECK_INT(g_prod_sends_ok, PROD_N);

    osal_queue_destroy(g_prod_q);
}

/* send_from_isr degrades to a non-blocking send on host (documented deviation):
 * it fills the queue, reports *woken = false, and then fails via the
 * timeout-0 path once the queue is full. */
static void test_from_isr_is_non_blocking(void)
{
    osal_queue_t q = osal_queue_create(1, sizeof(int));
    CHECK(q != NULL);

    int v = 7;
    bool woken = true;
    CHECK_INT(osal_queue_send_from_isr(q, &v, &woken), 0);
    CHECK(woken == false);
    /* queue now full: the ISR-form send returns the timeout-0 failure. */
    CHECK_INT(osal_queue_send_from_isr(q, &v, &woken), -ETIMEDOUT);

    osal_queue_destroy(q);
}

/* NULL and bad-argument guards (ADR 001 -errno). */
static void test_guards(void)
{
    int v = 0;
    CHECK_INT(osal_queue_send(NULL, &v, 0), -EINVAL);
    CHECK_INT(osal_queue_receive(NULL, &v, 0), -EINVAL);
    CHECK(osal_queue_create(0, sizeof(int)) == NULL);
    CHECK(osal_queue_create(4, 0) == NULL);
}

int main(void)
{
    test_fifo_order();
    test_full_no_wait();
    test_receive_after_send_cross_thread();
    test_blocking_send_drains_in_order();
    test_from_isr_is_non_blocking();
    test_guards();
    return t_report("test_osal_queue");
}
