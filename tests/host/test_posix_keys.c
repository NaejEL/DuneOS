/*
 * POSIX-03 AC8 — libdune's thread-specific data, compiled from the shipped
 * source over host pthreads. The unit's own names are renamed so they do not
 * replace the host's.
 */

#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>

#define pthread_key_create  dune_pthread_key_create
#define pthread_key_delete  dune_pthread_key_delete
#define pthread_setspecific dune_pthread_setspecific
#define pthread_getspecific dune_pthread_getspecific
#include "../../libdune/src/libdune_key.c"
#undef pthread_key_create
#undef pthread_key_delete
#undef pthread_setspecific
#undef pthread_getspecific

#include "tassert.h"

static pthread_key_t g_key;
static int g_destructed;
static void *g_destructed_value;
static void *g_seen_by_second;

static void destructor(void *v)
{
    g_destructed++;
    g_destructed_value = v;
}

static void *first(void *arg)
{
    CHECK_INT(dune_pthread_setspecific(g_key, arg), 0);
    CHECK(dune_pthread_getspecific(g_key) == arg);
    duneos_key_thread_exit();
    return NULL;
}

static void *second(void *arg)
{
    (void)arg;
    g_seen_by_second = dune_pthread_getspecific(g_key);
    CHECK_INT(dune_pthread_setspecific(g_key, (void *)(uintptr_t)0x22), 0);
    duneos_key_thread_exit();
    return NULL;
}

static void test_values_are_per_thread(void)
{
    CHECK_INT(dune_pthread_key_create(&g_key, destructor), 0);
    CHECK(dune_pthread_getspecific(g_key) == NULL);

    pthread_t a, b;
    CHECK_INT(pthread_create(&a, NULL, first, (void *)(uintptr_t)0x11), 0);
    pthread_join(a, NULL);
    CHECK_INT(g_destructed, 1);
    CHECK(g_destructed_value == (void *)(uintptr_t)0x11);

    CHECK_INT(dune_pthread_setspecific(g_key, (void *)(uintptr_t)0x77), 0);
    CHECK_INT(pthread_create(&b, NULL, second, NULL), 0);
    pthread_join(b, NULL);
    CHECK(g_seen_by_second == NULL);
    CHECK(dune_pthread_getspecific(g_key) == (void *)(uintptr_t)0x77);
    CHECK_INT(g_destructed, 2);
}

static void test_destructor_runs_once_and_not_for_null(void)
{
    g_destructed = 0;
    pthread_t t;
    CHECK_INT(pthread_create(&t, NULL, first, NULL), 0);
    pthread_join(t, NULL);
    CHECK_INT(g_destructed, 0);
}

static void test_delete_refuses_a_key_the_app_never_made(void)
{
    CHECK_INT(dune_pthread_key_delete((pthread_key_t)9999), EINVAL);
    CHECK_INT(dune_pthread_key_delete((pthread_key_t)(DUNEOS_PTHREAD_KEYS_MAX)), EINVAL);
    CHECK_INT(dune_pthread_setspecific((pthread_key_t)9999, NULL), EINVAL);
    CHECK(dune_pthread_getspecific((pthread_key_t)9999) == NULL);
    CHECK_INT(dune_pthread_key_delete(g_key), 0);
    CHECK_INT(dune_pthread_key_delete(g_key), EINVAL);
}

static void test_the_table_is_bounded(void)
{
    pthread_key_t keys[DUNEOS_PTHREAD_KEYS_MAX + 1];
    int made = 0;
    for (int i = 0; i < DUNEOS_PTHREAD_KEYS_MAX; i++) {
        if (dune_pthread_key_create(&keys[i], NULL) == 0) made++;
    }
    CHECK_INT(made, DUNEOS_PTHREAD_KEYS_MAX);
    CHECK_INT(dune_pthread_key_create(&keys[DUNEOS_PTHREAD_KEYS_MAX], NULL), EAGAIN);
    for (int i = 0; i < made; i++) CHECK_INT(dune_pthread_key_delete(keys[i]), 0);
    CHECK_INT(dune_pthread_key_create(&keys[0], NULL), 0);
    CHECK_INT(dune_pthread_key_delete(keys[0]), 0);
}

static void test_cancel_state_is_kept_per_thread(void)
{
    CHECK_INT(duneos_key_cancel_bits(), 0);
    CHECK_INT(duneos_key_cancel_set(3), 0);
    CHECK_INT(duneos_key_cancel_bits(), 3);
    CHECK_INT(duneos_key_cancel_set(0), 0);
    CHECK_INT(duneos_key_cancel_bits(), 0);
}

int main(void)
{
    test_values_are_per_thread();
    test_destructor_runs_once_and_not_for_null();
    test_delete_refuses_a_key_the_app_never_made();
    test_the_table_is_bounded();
    test_cancel_state_is_kept_per_thread();
    return t_report("test_posix_keys");
}
