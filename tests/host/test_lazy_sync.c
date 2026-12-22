/*
 * kernel/duneos_kernel/src/lazy_sync.c — the registry an exiting app's never-destroyed
 * mutexes, rwlocks and conds are reclaimed from (MAIN-FIX-01 G1), compiled from the
 * shipped source. A counter stands in for the kernel heap the objects live in.
 */

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include "duneos/lazy_sync.h"
#include "tassert.h"

static int s_a, s_b;
static int s_live;
static duneos_lazy_reg_t s_reg;

static uintptr_t obj_create(void)
{
    s_live++;
    return (uintptr_t)s_live * 16u;
}

static void note(const void *slot, uint32_t gen, duneos_lazy_kind_t kind, const void *addr,
                 uintptr_t handle)
{
    duneos_lazy_node_t *n = calloc(1, sizeof(*n));
    n->slot = slot; n->gen = gen; n->kind = kind; n->addr = addr; n->handle = handle;
    duneos_lazy_node_t *old = duneos_lazy_reg_add(&s_reg, n);
    free(old);
}

static int reap(const void *slot, uint32_t gen)
{
    int n = 0;
    duneos_lazy_node_t *t;
    while ((t = duneos_lazy_reg_take(&s_reg, slot, gen)) != NULL) {
        s_live--;
        n++;
        free(t);
    }
    return n;
}

static void test_an_app_that_never_destroys_loses_nothing_after_its_exit(void)
{
    int mutex_a, mutex_b, rw, cond;
    s_live = 0;
    note(&s_a, 1, DUNEOS_LAZY_MUTEX, &mutex_a, obj_create());
    note(&s_a, 1, DUNEOS_LAZY_MUTEX, &mutex_b, obj_create());
    note(&s_a, 1, DUNEOS_LAZY_RWLOCK, &rw, obj_create());
    note(&s_a, 1, DUNEOS_LAZY_COND, &cond, obj_create());
    CHECK_INT(s_live, 4);
    CHECK_INT(reap(&s_a, 1), 4);
    CHECK_INT(s_live, 0);
    CHECK(s_reg.head == NULL);
}

static void test_a_destroyed_object_is_not_destroyed_twice(void)
{
    int m1, m2;
    s_live = 0;
    note(&s_a, 1, DUNEOS_LAZY_MUTEX, &m1, obj_create());
    note(&s_a, 1, DUNEOS_LAZY_MUTEX, &m2, obj_create());

    duneos_lazy_node_t *gone = duneos_lazy_reg_forget(&s_reg, &m1);
    CHECK(gone != NULL);
    s_live--;
    free(gone);
    CHECK(duneos_lazy_reg_forget(&s_reg, &m1) == NULL);

    CHECK_INT(reap(&s_a, 1), 1);
    CHECK_INT(s_live, 0);
}

static void test_an_object_initialised_again_keeps_one_record(void)
{
    int m;
    s_live = 0;
    note(&s_a, 1, DUNEOS_LAZY_MUTEX, &m, obj_create());
    note(&s_a, 1, DUNEOS_LAZY_MUTEX, &m, 0x1234);
    CHECK_INT(reap(&s_a, 1), 1);
    CHECK_INT(s_live, 0);
}

static void test_reap_takes_only_the_exiting_instance(void)
{
    int m1, m2, m3;
    s_live = 0;
    note(&s_a, 1, DUNEOS_LAZY_MUTEX, &m1, obj_create());
    note(&s_a, 2, DUNEOS_LAZY_MUTEX, &m2, obj_create());
    note(&s_b, 1, DUNEOS_LAZY_COND, &m3, obj_create());
    CHECK_INT(reap(&s_a, 1), 1);
    CHECK_INT(s_live, 2);
    CHECK_INT(reap(&s_a, 2), 1);
    CHECK_INT(reap(&s_b, 1), 1);
    CHECK_INT(s_live, 0);
}

static void test_a_force_stopped_instance_is_never_destroyed(void)
{
    CHECK(duneos_lazy_reap_action(0) == DUNEOS_LAZY_REAP_DESTROY);
    CHECK(duneos_lazy_reap_action(1) == DUNEOS_LAZY_REAP_LEAK);
    CHECK(duneos_lazy_reap_action(5) == DUNEOS_LAZY_REAP_LEAK);
}

static void test_the_registry_is_bounded_and_counts_what_it_holds(void)
{
    static int objs[DUNEOS_LAZY_MAX + 1];
    s_live = 0;
    s_reg.count = 0;
    for (int i = 0; i < DUNEOS_LAZY_MAX; i++) {
        CHECK(!duneos_lazy_reg_full(&s_reg));
        note(&s_a, 7, DUNEOS_LAZY_MUTEX, &objs[i], obj_create());
    }
    CHECK(duneos_lazy_reg_full(&s_reg));
    CHECK_INT((int)s_reg.count, DUNEOS_LAZY_MAX);
    CHECK(duneos_lazy_reg_refuses(&s_reg, &objs[DUNEOS_LAZY_MAX]));
    CHECK(!duneos_lazy_reg_refuses(&s_reg, &objs[3]));
    note(&s_a, 7, DUNEOS_LAZY_MUTEX, &objs[3], obj_create());
    CHECK_INT((int)s_reg.count, DUNEOS_LAZY_MAX);
    free(duneos_lazy_reg_forget(&s_reg, &objs[0]));
    CHECK(!duneos_lazy_reg_full(&s_reg));
    CHECK_INT(reap(&s_a, 7), DUNEOS_LAZY_MAX - 1);
    CHECK_INT((int)s_reg.count, 0);
}

int main(void)
{
    test_a_force_stopped_instance_is_never_destroyed();
    test_the_registry_is_bounded_and_counts_what_it_holds();
    test_an_app_that_never_destroys_loses_nothing_after_its_exit();
    test_a_destroyed_object_is_not_destroyed_twice();
    test_an_object_initialised_again_keeps_one_record();
    test_reap_takes_only_the_exiting_instance();
    return t_report("lazy_sync");
}
