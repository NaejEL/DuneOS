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

static void test_exit_request_marks_only_the_exiting_instance(void)
{
    duneos_thread_reg_t r = { 0 };
    duneos_thread_reg_node_t n1, n2, n3, n4;

    duneos_thread_reg_add(&r, &n1, &s_a, 1);
    duneos_thread_reg_add(&r, &n2, &s_a, 1);
    duneos_thread_reg_add(&r, &n3, &s_b, 1);
    duneos_thread_reg_add(&r, &n4, &s_a, 2);
    CHECK(!n1.exit_req && !n2.exit_req && !n3.exit_req && !n4.exit_req);

    CHECK(duneos_thread_reg_request_exit(&r, &s_a, 1) == 2);
    CHECK(n1.exit_req && n2.exit_req);
    CHECK(!n3.exit_req && !n4.exit_req);
    CHECK(duneos_thread_reg_request_exit(&r, &s_a, 9) == 0);
}

static void test_count_drops_as_threads_leave_by_themselves(void)
{
    duneos_thread_reg_t r = { 0 };
    duneos_thread_reg_node_t n1, n2, n3;

    duneos_thread_reg_add(&r, &n1, &s_a, 1);
    duneos_thread_reg_add(&r, &n2, &s_a, 1);
    duneos_thread_reg_add(&r, &n3, &s_b, 1);
    CHECK(duneos_thread_reg_count(&r, &s_a, 1) == 2);

    CHECK(duneos_thread_reg_remove(&r, &n1));
    CHECK(duneos_thread_reg_count(&r, &s_a, 1) == 1);
    CHECK(duneos_thread_reg_remove(&r, &n2));
    CHECK(duneos_thread_reg_count(&r, &s_a, 1) == 0);
    CHECK(duneos_thread_reg_count(&r, &s_b, 1) == 1);
}

static void test_a_node_added_again_starts_without_an_exit_request(void)
{
    duneos_thread_reg_t r = { 0 };
    duneos_thread_reg_node_t n;

    duneos_thread_reg_add(&r, &n, &s_a, 1);
    CHECK(duneos_thread_reg_request_exit(&r, &s_a, 1) == 1);
    CHECK(duneos_thread_reg_remove(&r, &n));
    duneos_thread_reg_add(&r, &n, &s_a, 2);
    CHECK(!n.exit_req);
}

static void test_a_leaving_thread_is_waited_for_not_deleted(void)
{
    duneos_thread_reg_t r = { 0 };
    duneos_thread_reg_node_t n;
    unsigned pending = 0;

    duneos_thread_reg_add(&r, &n, &s_a, 4);
    CHECK(!n.leaving);
    n.task    = &n;
    n.leaving = true;
    CHECK(duneos_thread_reg_next_victim(&r, &s_a, 4, &pending) == NULL);
    CHECK(pending == 1);
    CHECK(!n.reaping);

    CHECK(duneos_thread_reg_remove(&r, &n));
    CHECK(duneos_thread_reg_next_victim(&r, &s_a, 4, &pending) == NULL);
    CHECK(pending == 0);
}

static void test_a_thread_inside_a_section_is_never_a_victim(void)
{
    duneos_thread_reg_t r = { 0 };
    duneos_thread_reg_node_t n1, n2;
    unsigned pending = 0;
    int t1, t2;

    duneos_thread_reg_add(&r, &n1, &s_a, 1);
    duneos_thread_reg_add(&r, &n2, &s_a, 1);
    n1.task = &t1;
    n2.task = &t2;

    CHECK(duneos_thread_reg_section(&r, &t1, 1));
    CHECK(duneos_thread_reg_section(&r, &t1, 1));
    CHECK(duneos_thread_reg_in_section(&r, &s_a, 1) == 1);

    duneos_thread_reg_node_t *v = duneos_thread_reg_next_victim(&r, &s_a, 1, &pending);
    CHECK(v == &n2);
    CHECK(duneos_thread_reg_next_victim(&r, &s_a, 1, &pending) == NULL);
    CHECK(pending == 2);

    CHECK(duneos_thread_reg_section(&r, &t1, -1));
    CHECK(duneos_thread_reg_next_victim(&r, &s_a, 1, &pending) == NULL);
    CHECK(duneos_thread_reg_section(&r, &t1, -1));
    CHECK(duneos_thread_reg_in_section(&r, &s_a, 1) == 0);
    CHECK(duneos_thread_reg_next_victim(&r, &s_a, 1, &pending) == &n1);
    CHECK(n1.reaping);

    CHECK(!duneos_thread_reg_section(&r, &s_b, 1));
}

static void test_a_thread_leaves_by_itself_after_its_section(void)
{
    duneos_thread_reg_t r = { 0 };
    duneos_thread_reg_node_t n;
    unsigned pending = 0;
    int t;

    duneos_thread_reg_add(&r, &n, &s_a, 4);
    n.task = &t;
    CHECK(duneos_thread_reg_section(&r, &t, 1));
    CHECK(duneos_thread_reg_request_exit(&r, &s_a, 4) == 1);
    CHECK(duneos_thread_reg_next_victim(&r, &s_a, 4, &pending) == NULL);
    CHECK(pending == 1);
    CHECK(duneos_thread_reg_section(&r, &t, -1));
    CHECK(n.exit_req);
    CHECK(duneos_thread_reg_remove(&r, &n));
    CHECK(duneos_thread_reg_count(&r, &s_a, 4) == 0);
}

static void test_the_depth_and_the_activity_mark_follow_sections(void)
{
    duneos_thread_reg_t r = { 0 };
    duneos_thread_reg_node_t n;
    int t, other;

    duneos_thread_reg_add(&r, &n, &s_a, 5);
    n.task = &t;
    CHECK(duneos_thread_reg_depth(&r, &t) == 0);
    CHECK(duneos_thread_reg_section(&r, &t, 1));
    CHECK(duneos_thread_reg_section(&r, &t, 1));
    CHECK(duneos_thread_reg_depth(&r, &t) == 2);
    CHECK(duneos_thread_reg_section(&r, &t, -1));
    CHECK(duneos_thread_reg_depth(&r, &t) == 1);
    CHECK(duneos_thread_reg_section(&r, &t, -1));
    CHECK(duneos_thread_reg_depth(&r, &t) == 0);
    CHECK(n.activity == 4);
    CHECK(duneos_thread_reg_activity(&r, &s_a, 5) == 4);
    CHECK(duneos_thread_reg_depth(&r, &other) == 0);
}

static void test_activity_is_counted_per_instance(void)
{
    duneos_thread_reg_t r = { 0 };
    duneos_thread_reg_node_t mine, busy;
    int t_mine, t_busy;

    duneos_thread_reg_add(&r, &mine, &s_a, 6);
    duneos_thread_reg_add(&r, &busy, &s_a, 7);
    mine.task = &t_mine;
    busy.task = &t_busy;
    CHECK(duneos_thread_reg_section(&r, &t_busy, 1));
    CHECK(duneos_thread_reg_section(&r, &t_busy, -1));
    CHECK(duneos_thread_reg_activity(&r, &s_a, 6) == 0);
    CHECK(duneos_thread_reg_activity(&r, &s_a, 7) == 2);
}

/* An SD command or a flash operation that completes under a thread's section is progress
 * for the reap of its app: it counts as activity, for that thread only. */
static void test_a_completed_operation_is_progress_of_its_thread(void)
{
    duneos_thread_reg_t r = { 0 };
    duneos_thread_reg_node_t mine, other;
    int t_mine, t_other, stranger;

    duneos_thread_reg_add(&r, &mine, &s_a, 8);
    duneos_thread_reg_add(&r, &other, &s_a, 9);
    mine.task = &t_mine;
    other.task = &t_other;
    CHECK(duneos_thread_reg_section(&r, &t_mine, 1));
    CHECK(duneos_thread_reg_activity(&r, &s_a, 8) == 1);
    CHECK(duneos_thread_reg_progress(&r, &t_mine));
    CHECK(duneos_thread_reg_progress(&r, &t_mine));
    CHECK(duneos_thread_reg_activity(&r, &s_a, 8) == 3);
    CHECK(duneos_thread_reg_activity(&r, &s_a, 9) == 0);
    CHECK(!duneos_thread_reg_progress(&r, &stranger));
    CHECK(duneos_thread_reg_depth(&r, &t_mine) == 1);
}

static void test_a_claimed_thread_that_entered_a_section_is_not_committed(void)
{
    duneos_thread_reg_t r = { 0 };
    duneos_thread_reg_node_t n;
    unsigned pending = 0;
    int t;

    duneos_thread_reg_add(&r, &n, &s_a, 2);
    n.task = &t;
    CHECK(duneos_thread_reg_next_victim(&r, &s_a, 2, &pending) == &n);
    CHECK(n.reaping);

    CHECK(duneos_thread_reg_section(&r, &t, 1));
    CHECK(!duneos_thread_reg_commit_victim(&n));
    CHECK(!n.reaping);
    CHECK(duneos_thread_reg_next_victim(&r, &s_a, 2, &pending) == NULL);

    CHECK(duneos_thread_reg_section(&r, &t, -1));
    CHECK(duneos_thread_reg_next_victim(&r, &s_a, 2, &pending) == &n);
    CHECK(duneos_thread_reg_commit_victim(&n));
    CHECK(n.reaping);
}

static void test_a_claimed_thread_neither_leaves_nor_unlinks_by_itself(void)
{
    duneos_thread_reg_t r = { 0 };
    duneos_thread_reg_node_t n;
    unsigned pending = 0;
    int t;

    duneos_thread_reg_add(&r, &n, &s_a, 3);
    n.task = &t;
    CHECK(duneos_thread_reg_may_unlink(&n));

    CHECK(duneos_thread_reg_next_victim(&r, &s_a, 3, &pending) == &n);
    CHECK(!duneos_thread_reg_begin_leave(&n));
    CHECK(!n.leaving);
    CHECK(!duneos_thread_reg_may_unlink(&n));

    CHECK(duneos_thread_reg_section(&r, &t, 1));
    CHECK(!duneos_thread_reg_commit_victim(&n));
    CHECK(duneos_thread_reg_may_unlink(&n));
    CHECK(duneos_thread_reg_begin_leave(&n));
    CHECK(n.leaving);
    CHECK(duneos_thread_reg_section(&r, &t, -1));
    CHECK(duneos_thread_reg_next_victim(&r, &s_a, 3, &pending) == NULL);
}

static void test_a_thread_ending_by_itself_under_a_claim_is_never_deleted(void)
{
    duneos_thread_reg_t r = { 0 };
    duneos_thread_reg_node_t n;
    unsigned pending = 0;
    int t;

    duneos_thread_reg_add(&r, &n, &s_a, 4);
    n.task = &t;

    CHECK(duneos_thread_reg_next_victim(&r, &s_a, 4, &pending) == &n);
    /* the thread's key destructor runs now and asks to unlink: refused while claimed */
    CHECK(!duneos_thread_reg_may_unlink(&n));
    /* the reaper stopped it afterwards: the commit must not delete a thread whose
     * destructor is already running */
    CHECK(!duneos_thread_reg_commit_victim(&n));
    CHECK(!n.reaping);
    CHECK(duneos_thread_reg_next_victim(&r, &s_a, 4, &pending) == NULL);
    CHECK(pending == 1);
    CHECK(duneos_thread_reg_may_unlink(&n));
    CHECK(duneos_thread_reg_remove(&r, &n));
    CHECK(duneos_thread_reg_count(&r, &s_a, 4) == 0);
}

static void test_a_node_left_linked_after_the_delete_is_found_by_its_handle(void)
{
    duneos_thread_reg_t r = { 0 };
    duneos_thread_reg_node_t n, other;
    unsigned pending = 0;
    int t, u;

    duneos_thread_reg_add(&r, &other, &s_a, 5);
    duneos_thread_reg_add(&r, &n, &s_a, 5);   /* the head of the list: the first victim */
    n.task = &t;
    other.task = &u;

    CHECK(duneos_thread_reg_stranded(&r, &s_a, 5, &t) == NULL);   /* not claimed */
    CHECK(duneos_thread_reg_next_victim(&r, &s_a, 5, &pending) == &n);
    CHECK(duneos_thread_reg_commit_victim(&n));
    /* the delete returned and nobody unlinked the node: the thread's key was gone already */
    CHECK(duneos_thread_reg_stranded(&r, &s_a, 5, &u) == NULL);   /* another task */
    CHECK(duneos_thread_reg_stranded(&r, &s_a, 6, &t) == NULL);   /* another instance */
    CHECK(duneos_thread_reg_stranded(&r, &s_b, 5, &t) == NULL);   /* another app */
    CHECK(duneos_thread_reg_stranded(&r, &s_a, 5, &t) == &n);
    CHECK(duneos_thread_reg_remove(&r, &n));
    CHECK(duneos_thread_reg_stranded(&r, &s_a, 5, &t) == NULL);   /* the destructor ran: nothing */
}

int main(void)
{
    test_a_node_left_linked_after_the_delete_is_found_by_its_handle();
    test_a_thread_ending_by_itself_under_a_claim_is_never_deleted();
    test_a_claimed_thread_that_entered_a_section_is_not_committed();
    test_a_claimed_thread_neither_leaves_nor_unlinks_by_itself();
    test_a_completed_operation_is_progress_of_its_thread();
    test_the_depth_and_the_activity_mark_follow_sections();
    test_activity_is_counted_per_instance();
    test_a_thread_inside_a_section_is_never_a_victim();
    test_a_thread_leaves_by_itself_after_its_section();
    test_a_leaving_thread_is_waited_for_not_deleted();
    test_exit_request_marks_only_the_exiting_instance();
    test_count_drops_as_threads_leave_by_themselves();
    test_a_node_added_again_starts_without_an_exit_request();
    test_reap_takes_only_the_exiting_instance();
    test_unstarted_thread_is_pending_not_a_victim();
    test_a_reaping_thread_stays_pending_until_it_removes_itself();
    return t_report("thread_reg");
}
