/*
 * kernel/duneos_kernel/src/thread_reg.c — the registry the supervisor reaps an
 * exiting app's threads from (POSIX-07), compiled from the shipped source.
 */

#include <stddef.h>

#include "duneos/thread_reg.h"
#include "tassert.h"

static int s_a, s_b;

static void test_reap_takes_only_the_exiting_instance(void)
{
    duneos_thread_reg_t r = { 0 };
    duneos_thread_reg_node_t n1, n2, n3, n4;
    unsigned pending = 99;

    duneos_thread_reg_add(&r, &n1, &s_a, 1);
    duneos_thread_reg_add(&r, &n2, &s_a, 1);
    duneos_thread_reg_add(&r, &n3, &s_b, 1);
    duneos_thread_reg_add(&r, &n4, &s_a, 2);
    n1.task = &n1; n2.task = &n2; n3.task = &n3; n4.task = &n4;

    int taken = 0;
    duneos_thread_reg_node_t *v;
    while ((v = duneos_thread_reg_next_victim(&r, &s_a, 1, &pending)) != NULL) {
        CHECK(v == &n1 || v == &n2);
        CHECK(v->reaping);
        taken++;
        CHECK(duneos_thread_reg_remove(&r, v));
    }
    CHECK(taken == 2);
    CHECK(pending == 0);
    CHECK(!n3.reaping && !n4.reaping);
    CHECK(r.head != NULL);
}

static void test_unstarted_thread_is_pending_not_a_victim(void)
{
    duneos_thread_reg_t r = { 0 };
    duneos_thread_reg_node_t n;
    unsigned pending = 0;

    duneos_thread_reg_add(&r, &n, &s_a, 7);
    CHECK(duneos_thread_reg_next_victim(&r, &s_a, 7, &pending) == NULL);
    CHECK(pending == 1);

    n.task = &n;
    CHECK(duneos_thread_reg_next_victim(&r, &s_a, 7, &pending) == &n);
    CHECK(pending == 0);
}

static void test_a_reaping_thread_stays_pending_until_it_removes_itself(void)
{
    duneos_thread_reg_t r = { 0 };
    duneos_thread_reg_node_t n;
    unsigned pending = 0;

    duneos_thread_reg_add(&r, &n, &s_a, 3);
    n.task = &n;
    CHECK(duneos_thread_reg_next_victim(&r, &s_a, 3, &pending) == &n);
    CHECK(duneos_thread_reg_next_victim(&r, &s_a, 3, &pending) == NULL);
    CHECK(pending == 1);

    CHECK(duneos_thread_reg_remove(&r, &n));
    CHECK(!duneos_thread_reg_remove(&r, &n));
    CHECK(duneos_thread_reg_next_victim(&r, &s_a, 3, &pending) == NULL);
    CHECK(pending == 0);
}

int main(void)
{
    test_reap_takes_only_the_exiting_instance();
    test_unstarted_thread_is_pending_not_a_victim();
    test_a_reaping_thread_stays_pending_until_it_removes_itself();
    return t_report("thread_reg");
}
