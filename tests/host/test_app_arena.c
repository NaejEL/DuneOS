/*
 * kernel/duneos_kernel/src/app_arena.c — the arena heap behind its lock
 * (TLSF-ARENA), compiled from the shipped source over a fake multi_heap that
 * fails the moment two tasks are inside it at once.
 */

#include <pthread.h>
#include <stdint.h>
#include <time.h>

#include "duneos/app_arena.h"
#include "multi_heap.h"
#include "tassert.h"

static volatile int g_inside;
static volatile int g_overlaps;
static volatile int g_calls;
static char         g_block[64];

static void enter(void)
{
    if (__sync_add_and_fetch(&g_inside, 1) != 1) g_overlaps++;
    g_calls++;
    struct timespec ts = { 0, 50000 };
    nanosleep(&ts, NULL);
}

static void leave(void)
{
    __sync_sub_and_fetch(&g_inside, 1);
}

void *multi_heap_malloc(multi_heap_handle_t h, size_t n)
{
    (void)h; (void)n;
    enter();
    leave();
    return g_block;
}

void *multi_heap_aligned_alloc(multi_heap_handle_t h, size_t n, size_t a)
{
    (void)h; (void)n; (void)a;
    enter();
    leave();
    return g_block;
}

void multi_heap_free(multi_heap_handle_t h, void *p)
{
    (void)h; (void)p;
    enter();
    leave();
}

void multi_heap_get_info(multi_heap_handle_t h, multi_heap_info_t *i)
{
    (void)h;
    enter();
    i->total_free_bytes   = 1000;
    i->largest_free_block = 400;
    leave();
}

static void test_without_arena(void)
{
    size_t l = 7, t = 7;
    CHECK(!duneos_arena_present());
    CHECK(duneos_arena_malloc(8) == NULL);
    CHECK(duneos_arena_aligned_alloc(16, 8) == NULL);
    CHECK(!duneos_arena_info(&l, &t));
    duneos_arena_free(g_block);
    CHECK_INT(g_calls, 0);
}

static void *hammer(void *arg)
{
    (void)arg;
    for (int i = 0; i < 200; i++) {
        size_t l, t;
        void *p = (i % 2) ? duneos_arena_malloc(16) : duneos_arena_aligned_alloc(16, 16);
        duneos_arena_info(&l, &t);
        duneos_arena_free(p);
    }
    return NULL;
}

static void test_calls_never_overlap(void)
{
    size_t l = 0, t = 0;
    duneos_arena_init((void *)&g_block);
    CHECK(duneos_arena_present());
    CHECK(duneos_arena_info(&l, &t));
    CHECK_INT((int)l, 400);
    CHECK_INT((int)t, 1000);

    pthread_t th[4];
    for (int i = 0; i < 4; i++) pthread_create(&th[i], NULL, hammer, NULL);
    for (int i = 0; i < 4; i++) pthread_join(th[i], NULL);

    CHECK_INT(g_overlaps, 0);
    CHECK(g_calls >= 4 * 200 * 3);
}

int main(void)
{
    test_without_arena();
    test_calls_never_overlap();
    return t_report("test_app_arena");
}
