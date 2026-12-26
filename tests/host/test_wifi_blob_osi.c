/* The WiFi adapter's OSAL members, with the return values and timeouts the blob expects of them. */
#include <stdatomic.h>
#include <stdlib.h>

#include "duneos/klog.h"
#include "duneos/osal.h"
#include "tassert.h"
#include "wifi_blob.h"

#define FOREVER 0xffffffffu

void klog_write(char level, const char *tag, const char *fmt, ...) { (void)level; (void)tag; (void)fmt; }

static int g_fail_mem, g_fail_queue, g_fail_timer, g_live;

void *__real_osal_mem_alloc(size_t size, uint32_t flags);
void *__wrap_osal_mem_alloc(size_t size, uint32_t flags)
{
    if (g_fail_mem) return NULL;
    void *p = __real_osal_mem_alloc(size, flags);
    if (p) g_live++;
    return p;
}

void *__real_osal_mem_calloc(size_t n, size_t size, uint32_t flags);
void *__wrap_osal_mem_calloc(size_t n, size_t size, uint32_t flags)
{
    if (g_fail_mem) return NULL;
    void *p = __real_osal_mem_calloc(n, size, flags);
    if (p) g_live++;
    return p;
}

void __real_osal_mem_free(void *p);
void __wrap_osal_mem_free(void *p)
{
    if (p) g_live--;
    __real_osal_mem_free(p);
}

osal_queue_t __real_osal_queue_create(uint32_t length, uint32_t item_size);
osal_queue_t __wrap_osal_queue_create(uint32_t length, uint32_t item_size)
{
    return g_fail_queue ? NULL : __real_osal_queue_create(length, item_size);
}

osal_utimer_t __real_osal_utimer_create(const char *name, osal_timer_cb_t cb, void *arg);
osal_utimer_t __wrap_osal_utimer_create(const char *name, osal_timer_cb_t cb, void *arg)
{
    return g_fail_timer ? NULL : __real_osal_utimer_create(name, cb, arg);
}

/* The host backend reports no interrupt wake-up of its own. */
static bool g_wakes;
int __real_osal_queue_send_from_isr(osal_queue_t queue, const void *item, bool *woken);
int __wrap_osal_queue_send_from_isr(osal_queue_t queue, const void *item, bool *woken)
{
    int rc = __real_osal_queue_send_from_isr(queue, item, woken);
    if (woken) *woken = g_wakes;
    return rc;
}

static void test_semaphores(void)
{
    void *s = wb_sem_create(2, 1);
    CHECK_INT(wb_sem_take(s, 0), 1);
    CHECK_INT(wb_sem_take(s, 0), 0);
    uint32_t t0 = osal_uptime_ms();
    CHECK_INT(wb_sem_take(s, 30), 0);
    CHECK(osal_uptime_ms() - t0 >= 29);
    CHECK_INT(wb_sem_give(s), 1);
    CHECK_INT(wb_sem_give(s), 1);
    CHECK_INT(wb_sem_give(s), 0);
    CHECK_INT(wb_sem_take(s, FOREVER), 1);
    wb_sem_delete(s);
}

static void test_mutexes_are_recursive(void)
{
    void *m = wb_mutex_create();
    CHECK_INT(wb_mutex_lock(m), 1);
    CHECK_INT(wb_mutex_lock(m), 1);
    CHECK_INT(wb_mutex_unlock(m), 1);
    CHECK_INT(wb_mutex_unlock(m), 1);
    CHECK_INT(wb_mutex_unlock(m), 0);
    wb_mutex_delete(m);
}

static void test_interrupt_lock(void)
{
    void *l = wb_lock_create();
    CHECK(l != NULL);
    uint32_t state = wb_int_disable(l);
    CHECK_INT(wb_int_disable(l), 0);
    wb_int_restore(l, state);
    wb_int_restore(l, state);
    osal_mem_free(l);
    g_fail_mem = 1;
    CHECK(wb_lock_create() == NULL);
    g_fail_mem = 0;
}

typedef struct { uint32_t signal, param; } msg_t;

static void test_queues(void)
{
    void *q = wb_queue_create(3, sizeof(msg_t));
    msg_t a = { 1, 10 }, b = { 2, 20 }, c = { 3, 30 }, out;
    CHECK_INT(wb_queue_send(q, &a, 10), 1);
    CHECK_INT(wb_queue_send_front(q, &b, 0), 1);
    CHECK_INT(osal_queue_count(q), 2);

    int32_t woken = 0;
    g_wakes = false;
    CHECK_INT(wb_queue_send_from_isr(q, &c, &woken), 1);
    CHECK_INT(woken, 0);
    g_wakes = true;
    CHECK_INT(wb_queue_send_from_isr(q, &c, &woken), 0);
    CHECK_INT(woken, 1);
    g_wakes = false;
    CHECK_INT(wb_queue_send_from_isr(q, &c, &woken), 0);
    CHECK_INT(woken, 1);   /* a later send leaves the wake of an earlier one */
    CHECK_INT(wb_queue_send_from_isr(q, &c, NULL), 0);
    CHECK_INT(wb_queue_send(q, &c, 5), 0);

    const uint32_t order[] = { 2, 1, 3 };
    for (int i = 0; i < 3; i++) {
        CHECK_INT(wb_queue_recv(q, &out, FOREVER), 1);
        CHECK_INT(out.signal, order[i]);
        CHECK_INT(out.param, order[i] * 10);
    }
    CHECK_INT(wb_queue_recv(q, &out, 5), 0);
    osal_queue_destroy(q);
}

static void test_the_radio_queue_carries_its_handle_first(void)
{
    int live = g_live;
    void *w = wb_wifi_queue_create(4, sizeof(msg_t));
    CHECK(w != NULL);
    void *handle = *(void **)w;
    msg_t in = { 7, 70 }, out = { 0, 0 };
    CHECK_INT(wb_queue_send(handle, &in, 0), 1);
    CHECK_INT(wb_queue_recv(handle, &out, 0), 1);
    CHECK_INT(out.param, 70);
    wb_wifi_queue_delete(w);
    wb_wifi_queue_delete(NULL);
    CHECK_INT(g_live, live);

    CHECK(wb_wifi_queue_create(0, 8) == NULL);
    g_fail_queue = 1;
    CHECK(wb_wifi_queue_create(4, 8) == NULL);
    g_fail_queue = 0;
    g_fail_mem = 1;
    CHECK(wb_wifi_queue_create(4, 8) == NULL);
    g_fail_mem = 0;
    CHECK_INT(g_live, live);
}

static void test_event_groups(void)
{
    void *g = osal_evgrp_create();
    CHECK_INT(wb_evgrp_set(g, 0x5), 0x5);
    CHECK_INT(wb_evgrp_wait(g, 0x1, 1, 0, 0), 0x5);
    CHECK_INT(wb_evgrp_wait(g, 0x5, 0, 1, 10), 0x4);
    CHECK_INT(wb_evgrp_clear(g, 0x4), 0x4);
    CHECK_INT(wb_evgrp_wait(g, 0x4, 0, 0, 0), 0);
    osal_evgrp_destroy(g);
}

static atomic_int g_ran;
static void      *g_sem_of_task;

static void blob_task(void *arg)
{
    g_sem_of_task = osal_task_sem();
    CHECK(osal_task_sem() == g_sem_of_task);
    atomic_store(&g_ran, *(int *)arg);
    osal_task_delete(NULL);
}

static void test_tasks(void)
{
    int arg = 42;
    void *handle = NULL;
    CHECK_INT(wb_task_create_on(blob_task, "wifi", 8192, &arg, 5, &handle, 0), 1);
    CHECK(handle != NULL);
    for (int i = 0; i < 5000 && !g_ran; i++) wb_task_delay(1);
    CHECK_INT(g_ran, 42);
    CHECK(g_sem_of_task != NULL && g_sem_of_task != osal_task_sem());

    g_ran = 0;
    CHECK_INT(wb_task_create(blob_task, "any", 8192, &arg, 5, &handle), 1);
    for (int i = 0; i < 5000 && !g_ran; i++) wb_task_delay(1);
    CHECK_INT(g_ran, 42);

    CHECK(wb_task_current() == osal_task_current());
    CHECK_INT(wb_priorities(), osal_max_priority() + 1);
    CHECK_INT(wb_ms_to_ticks(10), osal_ms_to_ticks(10));
}

static atomic_int g_a, g_b;

static void on_a(void *arg) { atomic_fetch_add((atomic_int *)arg, 1); }
static void on_b(void *arg) { (void)arg; atomic_fetch_add(&g_b, 1); }

static int wait_for(atomic_int *v, int n)
{
    for (int i = 0; i < 5000 && *v < n; i++) osal_delay_ms(1);
    return *v;
}

static void test_timers(void)
{
    wb_timer_t t;
    memset(&t, 0xa5, sizeof(t));   /* the blob does not clear a timer before its first setfn */
    wb_timer_disarm(&t);
    wb_timer_done(&t);
    wb_timer_arm(&t, 1, false);

    wb_timer_setfn(&t, on_a, &g_a);
    wb_timer_arm(&t, 20, false);
    CHECK_INT(wait_for(&g_a, 1), 1);
    osal_delay_ms(60);
    CHECK_INT(g_a, 1);

    wb_timer_arm_us(&t, 80000, false);
    wb_timer_disarm(&t);
    osal_delay_ms(120);
    CHECK_INT(g_a, 1);

    wb_timer_arm(&t, 10, true);
    CHECK(wait_for(&g_a, 4) >= 4);
    wb_timer_disarm(&t);
    int n = g_a;
    osal_delay_ms(60);
    CHECK(g_a <= n + 1);

    wb_timer_setfn(&t, on_b, NULL);   /* still set: the first function stays */
    n = g_a;
    wb_timer_arm(&t, 5, false);
    CHECK_INT(wait_for(&g_a, n + 1), n + 1);
    CHECK_INT(g_b, 0);

    wb_timer_arm(&t, 50, false);
    wb_timer_done(&t);
    wb_timer_done(&t);
    osal_delay_ms(90);
    CHECK_INT(g_a, n + 1);
    wb_timer_setfn(&t, on_b, NULL);
    wb_timer_arm_us(&t, 5000, false);
    CHECK_INT(wait_for(&g_b, 1), 1);
    wb_timer_done(&t);

    g_fail_timer = 1;
    wb_timer_setfn(&t, on_a, &g_a);
    g_fail_timer = 0;
    n = g_a;
    wb_timer_arm(&t, 1, false);
    wb_timer_disarm(&t);
    wb_timer_done(&t);
    CHECK_INT(g_a, n);
    wb_timer_setfn(&t, on_a, &g_a);
    wb_timer_arm(&t, 1, false);
    CHECK_INT(wait_for(&g_a, n + 1), n + 1);
    wb_timer_done(&t);
}

static void test_memory(void)
{
    int live = g_live;
    uint8_t *z[] = { wb_calloc(4, 8), wb_zalloc(32), wb_dma_calloc(4, 8), wb_dma_zalloc(32) };
    for (unsigned i = 0; i < 4; i++) {
        CHECK(z[i] != NULL);
        for (int k = 0; k < 32; k++) CHECK_INT(z[i][k], 0);
        osal_mem_free(z[i]);
    }
    char *p = wb_malloc(4);
    memcpy(p, "abc", 4);
    p = wb_realloc(p, 400);
    CHECK_STR(p, "abc");
    osal_mem_free(p);
    p = wb_dma_malloc(4);
    memcpy(p, "xyz", 4);
    p = wb_dma_realloc(p, 400);
    CHECK_STR(p, "xyz");
    osal_mem_free(p);
    osal_mem_free(NULL);
    CHECK_INT(g_live, live);
    g_fail_mem = 1;
    CHECK(wb_malloc(4) == NULL && wb_zalloc(4) == NULL && wb_dma_malloc(4) == NULL);
    g_fail_mem = 0;
}

int main(void)
{
    test_semaphores();
    test_mutexes_are_recursive();
    test_interrupt_lock();
    test_queues();
    test_the_radio_queue_carries_its_handle_first();
    test_event_groups();
    test_tasks();
    test_timers();
    test_memory();
    return t_report("test_wifi_blob_osi");
}
