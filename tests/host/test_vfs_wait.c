/*
 * test_vfs_wait.c — the native VFS wait queues, from the shipped source,
 * against the host OSAL backend: task and ISR notify, a timeout that is never
 * early, stop-wake, reaping a deleted task's waiter, and no heap use per wait.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#include "duneos/vfs_wait.h"
#include "tassert.h"

/* tests/host/Makefile links this suite with --wrap on the allocator. */
static unsigned long heap_calls;
void *__real_malloc(size_t n);
void *__real_calloc(size_t n, size_t m);
void *__real_realloc(void *p, size_t n);
void *__wrap_malloc(size_t n)           { heap_calls++; return __real_malloc(n); }
void *__wrap_calloc(size_t n, size_t m) { heap_calls++; return __real_calloc(n, m); }
void *__wrap_realloc(void *p, size_t n) { heap_calls++; return __real_realloc(p, n); }

#define WAIT_SLICE_MS   2000
#define NOTIFY_DELAY_US 30000
#define WAITS_COUNTED   1000

static duneos_vfs_waitq_t q;

static void set_fds(duneos_vfs_wait_set_t *s, uint32_t kind, const int *fds, int n)
{
    memset(s, 0, sizeof(*s));
    for (int k = 0; k < DUNEOS_VFS_WAIT_KINDS; k++) {
        if (!(kind & (1u << k))) continue;
        for (int i = 0; i < n; i++) s->mask[k] |= (uint64_t)1 << fds[i];
    }
}

static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}

typedef struct {
    int      fd;
    uint32_t kinds;
    bool     isr;
    const void *stop_owner;
} poke_t;

static void *poke(void *raw)
{
    poke_t *p = raw;
    usleep(NOTIFY_DELAY_US);
    if (p->stop_owner) {
        duneos_vfs_wait_wake_task(&q, p->stop_owner);
    } else if (p->isr) {
        bool woken = false;
        duneos_vfs_wait_notify_isr(&q, p->fd, p->kinds, &woken);
    } else {
        duneos_vfs_wait_notify(&q, p->fd, p->kinds);
    }
    return NULL;
}

static void run_poke(poke_t *p, pthread_t *th)
{
    CHECK_INT(pthread_create(th, NULL, poke, p), 0);
}

static void test_task_notify_wakes_a_waiter_on_n_fds(void)
{
    static const int fds[] = { 3, 9, 40, 63 };
    duneos_vfs_wait_set_t watch, ready;
    set_fds(&watch, DUNEOS_VFS_WAIT_READ, fds, 4);

    int idx = duneos_vfs_wait_begin(&q, &q, &watch);
    CHECK(idx >= 0);

    poke_t p = { .fd = 40, .kinds = DUNEOS_VFS_WAIT_READ };
    pthread_t th;
    run_poke(&p, &th);
    CHECK_INT(duneos_vfs_wait_block(&q, idx, WAIT_SLICE_MS, &ready), 1);
    pthread_join(th, NULL);

    CHECK(ready.mask[0] == ((uint64_t)1 << 40));
    CHECK(ready.mask[1] == 0);
    duneos_vfs_wait_end(&q, idx);
    CHECK_INT(duneos_vfs_wait_active(&q), 0);
}

static void test_isr_notify_wakes_a_waiter(void)
{
    static const int fds[] = { 5, 6 };
    duneos_vfs_wait_set_t watch, ready;
    set_fds(&watch, DUNEOS_VFS_WAIT_READ, fds, 2);

    int idx = duneos_vfs_wait_begin(&q, &q, &watch);
    poke_t p = { .fd = 6, .kinds = DUNEOS_VFS_WAIT_READ, .isr = true };
    pthread_t th;
    run_poke(&p, &th);
    CHECK_INT(duneos_vfs_wait_block(&q, idx, WAIT_SLICE_MS, &ready), 1);
    pthread_join(th, NULL);

    CHECK(ready.mask[0] == ((uint64_t)1 << 6));
    duneos_vfs_wait_end(&q, idx);
}

static void test_write_and_except_kinds_are_separate(void)
{
    static const int fds[] = { 12 };
    duneos_vfs_wait_set_t watch, ready;
    set_fds(&watch, DUNEOS_VFS_WAIT_WRITE, fds, 1);

    int idx = duneos_vfs_wait_begin(&q, &q, &watch);
    CHECK_INT(duneos_vfs_wait_notify(&q, 12, DUNEOS_VFS_WAIT_READ), 0);
    CHECK_INT(duneos_vfs_wait_notify(&q, 13, DUNEOS_VFS_WAIT_WRITE), 0);
    CHECK_INT(duneos_vfs_wait_block(&q, idx, 0, &ready), 0);

    CHECK_INT(duneos_vfs_wait_notify(&q, 12, DUNEOS_VFS_WAIT_WRITE | DUNEOS_VFS_WAIT_READ), 1);
    CHECK_INT(duneos_vfs_wait_block(&q, idx, WAIT_SLICE_MS, &ready), 1);
    CHECK(ready.mask[1] == ((uint64_t)1 << 12));
    CHECK(ready.mask[0] == 0);
    duneos_vfs_wait_end(&q, idx);
}

static void test_a_notify_before_block_is_not_lost(void)
{
    static const int fds[] = { 20 };
    duneos_vfs_wait_set_t watch, ready;
    set_fds(&watch, DUNEOS_VFS_WAIT_READ, fds, 1);

    int idx = duneos_vfs_wait_begin(&q, &q, &watch);
    CHECK_INT(duneos_vfs_wait_notify(&q, 20, DUNEOS_VFS_WAIT_READ), 1);
    CHECK_INT(duneos_vfs_wait_block(&q, idx, OSAL_WAIT_FOREVER, &ready), 1);
    duneos_vfs_wait_end(&q, idx);

    /* The semaphore token that notify left must not wake the next wait. */
    idx = duneos_vfs_wait_begin(&q, &q, &watch);
    CHECK_INT(duneos_vfs_wait_block(&q, idx, 20, &ready), 0);
    duneos_vfs_wait_end(&q, idx);
}

static void test_timeout_returns_zero_and_never_early(void)
{
    static const int fds[] = { 1 };
    duneos_vfs_wait_set_t watch, ready;
    set_fds(&watch, DUNEOS_VFS_WAIT_READ, fds, 1);

    static const uint32_t timeouts[] = { 1, 7, 25, 60 };
    for (unsigned i = 0; i < sizeof(timeouts) / sizeof(timeouts[0]); i++) {
        int idx = duneos_vfs_wait_begin(&q, &q, &watch);
        uint64_t t0 = now_ns();
        CHECK_INT(duneos_vfs_wait_block(&q, idx, timeouts[i], &ready), 0);
        uint64_t took = now_ns() - t0;
        CHECK(took >= (uint64_t)timeouts[i] * 1000000u);
        duneos_vfs_wait_end(&q, idx);
    }
}

static void test_zero_timeout_polls(void)
{
    static const int fds[] = { 2 };
    duneos_vfs_wait_set_t watch, ready;
    set_fds(&watch, DUNEOS_VFS_WAIT_READ, fds, 1);

    int idx = duneos_vfs_wait_begin(&q, &q, &watch);
    CHECK_INT(duneos_vfs_wait_block(&q, idx, 0, &ready), 0);
    duneos_vfs_wait_notify(&q, 2, DUNEOS_VFS_WAIT_READ);
    CHECK_INT(duneos_vfs_wait_block(&q, idx, 0, &ready), 1);
    duneos_vfs_wait_end(&q, idx);
}

static void test_stop_wake_returns_eintr_whatever_is_watched(void)
{
    static const int fds[] = { 4, 50 };
    uint32_t kinds[] = { DUNEOS_VFS_WAIT_READ, DUNEOS_VFS_WAIT_WRITE,
                         DUNEOS_VFS_WAIT_EXCEPT,
                         DUNEOS_VFS_WAIT_READ | DUNEOS_VFS_WAIT_WRITE };
    for (unsigned i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
        duneos_vfs_wait_set_t watch, ready;
        set_fds(&watch, kinds[i], fds, 2);

        int idx = duneos_vfs_wait_begin(&q, &fds, &watch);
        poke_t p = { .stop_owner = &fds };
        pthread_t th;
        run_poke(&p, &th);
        CHECK_INT(duneos_vfs_wait_block(&q, idx, OSAL_WAIT_FOREVER, &ready), -EINTR);
        pthread_join(th, NULL);
        duneos_vfs_wait_end(&q, idx);
    }
}

static void test_stop_wake_only_touches_its_owner(void)
{
    static const int fds[] = { 7 };
    int other;
    duneos_vfs_wait_set_t watch, ready;
    set_fds(&watch, DUNEOS_VFS_WAIT_READ, fds, 1);

    int idx = duneos_vfs_wait_begin(&q, &q, &watch);
    CHECK_INT(duneos_vfs_wait_wake_task(&q, &other), 0);
    CHECK_INT(duneos_vfs_wait_block(&q, idx, 10, &ready), 0);
    duneos_vfs_wait_end(&q, idx);
}

static void test_a_reaped_waiter_is_never_notified(void)
{
    static const int fds[] = { 8 };
    int dead_task, live_task;
    duneos_vfs_wait_set_t watch;
    set_fds(&watch, DUNEOS_VFS_WAIT_READ, fds, 1);

    int dead1 = duneos_vfs_wait_begin(&q, &dead_task, &watch);
    int dead2 = duneos_vfs_wait_begin(&q, &dead_task, &watch);
    int live  = duneos_vfs_wait_begin(&q, &live_task, &watch);
    CHECK(dead1 >= 0 && dead2 >= 0 && live >= 0);

    CHECK_INT(duneos_vfs_wait_reap(&q, &dead_task), 2);
    CHECK_INT(duneos_vfs_wait_active(&q), 1);
    CHECK_INT(duneos_vfs_wait_notify(&q, 8, DUNEOS_VFS_WAIT_READ), 1);
    CHECK_INT(duneos_vfs_wait_wake_task(&q, &dead_task), 0);
    CHECK_INT(duneos_vfs_wait_reap(&q, &dead_task), 0);

    duneos_vfs_wait_end(&q, live);
    CHECK_INT(duneos_vfs_wait_notify(&q, 8, DUNEOS_VFS_WAIT_READ), 0);
}

static void test_the_table_refuses_the_ninth_waiter(void)
{
    static const int fds[] = { 1 };
    duneos_vfs_wait_set_t watch;
    int idx[DUNEOS_VFS_WAIT_MAX];
    set_fds(&watch, DUNEOS_VFS_WAIT_READ, fds, 1);

    for (int i = 0; i < DUNEOS_VFS_WAIT_MAX; i++) {
        idx[i] = duneos_vfs_wait_begin(&q, &q, &watch);
        CHECK(idx[i] >= 0);
    }
    CHECK_INT(duneos_vfs_wait_begin(&q, &q, &watch), -ENOMEM);
    duneos_vfs_wait_end(&q, idx[3]);
    CHECK_INT(duneos_vfs_wait_begin(&q, &q, &watch), idx[3]);
    CHECK_INT(duneos_vfs_wait_reap(&q, &q), DUNEOS_VFS_WAIT_MAX);
}

static void test_a_fd_out_of_range_notifies_nobody(void)
{
    static const int fds[] = { 0 };
    duneos_vfs_wait_set_t watch;
    set_fds(&watch, DUNEOS_VFS_WAIT_READ, fds, 1);

    int idx = duneos_vfs_wait_begin(&q, &q, &watch);
    CHECK_INT(duneos_vfs_wait_notify(&q, -1, DUNEOS_VFS_WAIT_READ), 0);
    CHECK_INT(duneos_vfs_wait_notify(&q, DUNEOS_VFS_FD_MAX, DUNEOS_VFS_WAIT_READ), 0);
    duneos_vfs_wait_end(&q, idx);
}

static void test_a_wait_allocates_nothing(void)
{
    static const int fds[] = { 10, 11 };
    duneos_vfs_wait_set_t watch, ready;
    set_fds(&watch, DUNEOS_VFS_WAIT_READ, fds, 2);

    unsigned long before = heap_calls;
    for (int i = 0; i < WAITS_COUNTED; i++) {
        int idx = duneos_vfs_wait_begin(&q, &q, &watch);
        if (i % 2) duneos_vfs_wait_notify(&q, 11, DUNEOS_VFS_WAIT_READ);
        else duneos_vfs_wait_notify_isr(&q, 10, DUNEOS_VFS_WAIT_READ, NULL);
        CHECK_INT(duneos_vfs_wait_block(&q, idx, 0, &ready), 1);
        duneos_vfs_wait_end(&q, idx);
    }
    CHECK(heap_calls == before);
}

static void test_a_mask_notify_marks_every_watched_fd_under_one_call(void)
{
    static const int fds[] = { 3, 9, 40 };
    duneos_vfs_wait_set_t watch, ready;
    set_fds(&watch, DUNEOS_VFS_WAIT_READ, fds, 3);
    int idx = duneos_vfs_wait_begin(&q, &q, &watch);

    uint64_t mask = ((uint64_t)1 << 3) | ((uint64_t)1 << 40) | ((uint64_t)1 << 20);
    CHECK_INT(duneos_vfs_wait_notify_mask(&q, 0, DUNEOS_VFS_WAIT_READ), 0);
    CHECK_INT(duneos_vfs_wait_notify_mask(&q, mask, DUNEOS_VFS_WAIT_READ), 1);
    CHECK_INT(duneos_vfs_wait_block(&q, idx, 0, &ready), 1);
    CHECK(ready.mask[0] == (((uint64_t)1 << 3) | ((uint64_t)1 << 40)));

    CHECK_INT(duneos_vfs_wait_notify_mask(&q, mask, DUNEOS_VFS_WAIT_WRITE), 0);
    bool woken = false;
    CHECK_INT(duneos_vfs_wait_notify_mask_isr(&q, (uint64_t)1 << 9, DUNEOS_VFS_WAIT_READ, &woken), 1);
    CHECK(ready.mask[0] != 0);
    duneos_vfs_wait_end(&q, idx);
}

static void test_rearm_forgets_the_bits_seen_and_keeps_a_stop(void)
{
    static const int fds[] = { 6 };
    duneos_vfs_wait_set_t watch, ready;
    set_fds(&watch, DUNEOS_VFS_WAIT_READ, fds, 1);
    int idx = duneos_vfs_wait_begin(&q, &q, &watch);

    duneos_vfs_wait_notify(&q, 6, DUNEOS_VFS_WAIT_READ);
    CHECK_INT(duneos_vfs_wait_block(&q, idx, 0, &ready), 1);
    duneos_vfs_wait_rearm(&q, idx);
    CHECK_INT(duneos_vfs_wait_block(&q, idx, 5, &ready), 0);

    duneos_vfs_wait_notify(&q, 6, DUNEOS_VFS_WAIT_READ);
    CHECK_INT(duneos_vfs_wait_block(&q, idx, 0, &ready), 1);

    duneos_vfs_wait_wake_task(&q, &q);
    duneos_vfs_wait_rearm(&q, idx);
    CHECK_INT(duneos_vfs_wait_block(&q, idx, 5, &ready), -EINTR);
    duneos_vfs_wait_rearm(&q, -1);
    duneos_vfs_wait_end(&q, idx);
}

int main(void)
{
    CHECK_INT(duneos_vfs_wait_init(&q), 0);

    test_a_mask_notify_marks_every_watched_fd_under_one_call();
    test_rearm_forgets_the_bits_seen_and_keeps_a_stop();
    test_task_notify_wakes_a_waiter_on_n_fds();
    test_isr_notify_wakes_a_waiter();
    test_write_and_except_kinds_are_separate();
    test_a_notify_before_block_is_not_lost();
    test_timeout_returns_zero_and_never_early();
    test_zero_timeout_polls();
    test_stop_wake_returns_eintr_whatever_is_watched();
    test_stop_wake_only_touches_its_owner();
    test_a_reaped_waiter_is_never_notified();
    test_the_table_refuses_the_ninth_waiter();
    test_a_fd_out_of_range_notifies_nobody();
    test_a_wait_allocates_nothing();

    duneos_vfs_wait_deinit(&q);
    return t_report("test_vfs_wait");
}
