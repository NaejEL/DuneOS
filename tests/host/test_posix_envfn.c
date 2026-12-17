/*
 * POSIX-04 AC6 — libdune's getenv/setenv/unsetenv and the lock layer under
 * them, compiled from the shipped sources over host pthreads. The unit's names
 * are renamed so they do not replace the host's.
 */
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define getenv   dune_getenv
#define setenv   dune_setenv
#define unsetenv dune_unsetenv
#define environ  dune_environ
#include "../../libdune/src/libdune_lock.c"
#include "../../libdune/src/libdune_env.c"
#undef getenv
#undef setenv
#undef unsetenv
#undef environ

#include "tassert.h"

static void test_setenv_overwrite_rules(void)
{
    CHECK_INT(dune_setenv("X", "1", 0), 0);
    CHECK_STR(dune_getenv("X"), "1");
    CHECK_INT(dune_setenv("X", "2", 0), 0);
    CHECK_STR(dune_getenv("X"), "1");
    CHECK_INT(dune_setenv("X", "2", 1), 0);
    CHECK_STR(dune_getenv("X"), "2");
    CHECK_INT(dune_setenv("X", "a longer value than before", 1), 0);
    CHECK_STR(dune_getenv("X"), "a longer value than before");
}

static void test_unsetenv_removes_the_name(void)
{
    CHECK_INT(dune_setenv("Y", "v", 1), 0);
    CHECK_INT(dune_unsetenv("Y"), 0);
    CHECK(dune_getenv("Y") == NULL);
    CHECK_INT(dune_unsetenv("Y"), 0);
}

static void test_bad_names_are_einval(void)
{
    errno = 0;
    CHECK_INT(dune_setenv("A=B", "v", 1), -1);
    CHECK_INT(errno, EINVAL);
    errno = 0;
    CHECK_INT(dune_setenv("", "v", 1), -1);
    CHECK_INT(errno, EINVAL);
    errno = 0;
    CHECK_INT(dune_unsetenv("A=B"), -1);
    CHECK_INT(errno, EINVAL);
    CHECK(dune_getenv("") == NULL);
    CHECK(dune_getenv("A=B") == NULL);
}

static void test_a_name_is_not_a_prefix_match(void)
{
    CHECK_INT(dune_setenv("PATHX", "x", 1), 0);
    CHECK(dune_getenv("PATH") == NULL);
    CHECK_INT(dune_setenv("PATH", "p", 1), 0);
    CHECK_STR(dune_getenv("PATH"), "p");
    CHECK_STR(dune_getenv("PATHX"), "x");
}

static void test_the_kernels_array_is_adopted_and_extended(void)
{
    char **array = malloc(3 * sizeof(*array));
    array[0] = strdup("FOO=bar");
    array[1] = strdup("KEEP=1");
    array[2] = NULL;
    dune_environ = array;
    CHECK_STR(dune_getenv("FOO"), "bar");
    CHECK_INT(dune_setenv("FOO", "baz", 1), 0);
    CHECK_INT(dune_setenv("NEW", "n", 1), 0);
    CHECK_STR(dune_getenv("FOO"), "baz");
    CHECK_STR(dune_getenv("KEEP"), "1");
    CHECK_STR(dune_getenv("NEW"), "n");
    CHECK_INT(dune_unsetenv("KEEP"), 0);
    CHECK(dune_getenv("KEEP") == NULL);
    CHECK_STR(dune_getenv("NEW"), "n");
}

#define THREADS 4
#define ROUNDS  10000

static void *worker(void *arg)
{
    long id = (long)arg;
    char name[16], value[16];
    snprintf(name, sizeof(name), "T%ld", id);
    for (int i = 0; i < ROUNDS; i++) {
        snprintf(value, sizeof(value), "%d", i);
        if (dune_setenv(name, value, 1) != 0) return (void *)1;
        const char *got = dune_getenv(name);
        if (!got || strcmp(got, value) != 0) return (void *)2;
    }
    return NULL;
}

static void test_four_threads_leave_every_name_present(void)
{
    pthread_t t[THREADS];
    for (long i = 0; i < THREADS; i++)
        CHECK_INT(pthread_create(&t[i], NULL, worker, (void *)i), 0);
    for (int i = 0; i < THREADS; i++) {
        void *ret = (void *)99;
        pthread_join(t[i], &ret);
        CHECK(ret == NULL);
    }
    for (int i = 0; i < THREADS; i++) {
        char name[16], value[16];
        snprintf(name, sizeof(name), "T%d", i);
        snprintf(value, sizeof(value), "%d", ROUNDS - 1);
        const char *got = dune_getenv(name);
        CHECK(got != NULL);
        if (got) CHECK_STR(got, value);
    }
}

static void test_the_lock_is_recursive(void)
{
    __retarget_lock_acquire_recursive(&__lock___libc_recursive_mutex);
    __retarget_lock_acquire_recursive(&__lock___libc_recursive_mutex);
    CHECK_INT(dune_setenv("R", "1", 1), 0);
    __retarget_lock_release_recursive(&__lock___libc_recursive_mutex);
    __retarget_lock_release_recursive(&__lock___libc_recursive_mutex);

    struct __lock *l = NULL;
    __retarget_lock_init_recursive(&l);
    __retarget_lock_acquire_recursive(l);
    __retarget_lock_acquire_recursive(l);
    __retarget_lock_release_recursive(l);
    __retarget_lock_release_recursive(l);
    __retarget_lock_close_recursive(l);
    CHECK_INT(l != NULL, 1);
}

int main(void)
{
    test_setenv_overwrite_rules();
    test_unsetenv_removes_the_name();
    test_bad_names_are_einval();
    test_a_name_is_not_a_prefix_match();
    test_the_kernels_array_is_adopted_and_extended();
    test_four_threads_leave_every_name_present();
    test_the_lock_is_recursive();
    return t_report("test_posix_envfn");
}
