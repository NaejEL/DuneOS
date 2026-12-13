/*
 * kernel/duneos_kernel/src/captured_state.c — who is captured, who may run,
 * and whose exit code is whose (EXIT-01), compiled from the shipped source.
 * Tasks are the addresses of local objects: only their identity matters.
 */

#include <errno.h>
#include <string.h>

#include "duneos/captured_state.h"
#include "tassert.h"

static int  task_a, task_b, task_c;
static void *const A = &task_a;
static void *const B = &task_b;
static void *const C = &task_c;
static int  env_a, env_b;
static const int manifest_a = 1;

static void fresh(duneos_captured_state_t *s)
{
    memset(s, 0, sizeof(*s));
}

static void run_a(duneos_captured_state_t *s)
{
    CHECK_INT(duneos_captured_acquire(s, A, true), 0);
    CHECK_INT(duneos_captured_enter(s, A, &manifest_a, &env_a), 0);
}

/* (a) */
static void test_only_the_runner_is_captured(void)
{
    duneos_captured_state_t s;
    fresh(&s);
    CHECK(!duneos_captured_is(&s, A));
    run_a(&s);
    CHECK(duneos_captured_is(&s, A));
    CHECK(!duneos_captured_is(&s, B));
    CHECK(!duneos_captured_is(&s, NULL));
    CHECK(s.manifest == &manifest_a);

    /* A spawned app exiting while A runs is not unwound, and A's code is
     * left alone. */
    CHECK(duneos_captured_exit(&s, B, 9) == NULL);
    CHECK(duneos_captured_exit(&s, A, 3) == &env_a);
    duneos_captured_leave(&s, A);
    CHECK_INT(duneos_captured_last_code(&s, A), 3);
    CHECK_INT(duneos_captured_last_code(&s, B), 0);
}

/* (b) */
static void test_leave_ends_capture(void)
{
    duneos_captured_state_t s;
    fresh(&s);
    run_a(&s);
    duneos_captured_leave(&s, A);
    CHECK(!duneos_captured_is(&s, A));
    CHECK(s.checkpoint == NULL);
    CHECK(duneos_captured_exit(&s, A, 4) == NULL);

    /* Between leave and release A still holds the run. */
    CHECK_INT(duneos_captured_acquire(&s, B, true), -EBUSY);
    duneos_captured_release(&s, A);
    CHECK_INT(duneos_captured_acquire(&s, B, true), 0);
}

/* (c) and (d), told apart. */
static void test_busy_and_nested_differ(void)
{
    duneos_captured_state_t s;
    fresh(&s);
    CHECK_INT(duneos_captured_acquire(&s, A, true), 0);
    CHECK_INT(duneos_captured_acquire(&s, B, true), -EBUSY);
    CHECK_INT(duneos_captured_acquire(&s, A, true), -EDEADLK);
    CHECK(-EBUSY != -EDEADLK);
    CHECK_INT(duneos_captured_enter(&s, A, &manifest_a, &env_a), 0);
    CHECK_INT(duneos_captured_acquire(&s, B, true), -EBUSY);
    CHECK_INT(duneos_captured_acquire(&s, A, true), -EDEADLK);

    /* A refused caller changes nothing. */
    CHECK(s.owner == A);
    CHECK(duneos_captured_is(&s, A));
    CHECK(s.checkpoint == &env_a);
    CHECK_INT(duneos_captured_acquire(&s, NULL, true), -EINVAL);
}

/* (e) */
static void test_reap_frees_everything(void)
{
    duneos_captured_state_t s;
    fresh(&s);
    run_a(&s);
    CHECK(duneos_captured_exit(&s, A, 7) == &env_a);
    duneos_captured_reap(&s, A);
    CHECK(!duneos_captured_is(&s, A));
    CHECK(s.owner == NULL);
    CHECK(s.checkpoint == NULL);
    CHECK(s.manifest == NULL);
    CHECK_INT(duneos_captured_acquire(&s, B, true), 0);
    CHECK_INT(duneos_captured_enter(&s, B, NULL, &env_b), 0);
    CHECK(duneos_captured_is(&s, B));

    /* Reaping a bystander touches nothing of B's. */
    duneos_captured_reap(&s, C);
    CHECK(duneos_captured_is(&s, B));
    CHECK(s.checkpoint == &env_b);
}

static void test_reap_drops_the_dead_task_code(void)
{
    duneos_captured_state_t s;
    fresh(&s);
    run_a(&s);
    duneos_captured_exit(&s, A, 5);
    duneos_captured_leave(&s, A);
    duneos_captured_release(&s, A);
    CHECK_INT(duneos_captured_last_code(&s, A), 5);
    /* The relaunched host reuses the handle; it must not read the old code. */
    duneos_captured_reap(&s, A);
    CHECK_INT(duneos_captured_last_code(&s, A), 0);
}

/* AC8: B's run between A's release and A's read does not touch A's code. */
static void test_exit_code_is_per_task(void)
{
    duneos_captured_state_t s;
    fresh(&s);
    run_a(&s);
    duneos_captured_exit(&s, A, 2);
    duneos_captured_leave(&s, A);
    duneos_captured_release(&s, A);

    CHECK_INT(duneos_captured_acquire(&s, B, true), 0);
    CHECK_INT(duneos_captured_enter(&s, B, NULL, &env_b), 0);
    CHECK(duneos_captured_exit(&s, B, 8) == &env_b);
    duneos_captured_leave(&s, B);
    duneos_captured_release(&s, B);

    CHECK_INT(duneos_captured_last_code(&s, A), 2);
    CHECK_INT(duneos_captured_last_code(&s, B), 8);

    /* A body that returns without duneos_exit reads 0, not the last code. */
    run_a(&s);
    duneos_captured_leave(&s, A);
    duneos_captured_release(&s, A);
    CHECK_INT(duneos_captured_last_code(&s, A), 0);
    CHECK_INT(duneos_captured_last_code(&s, B), 8);
}

static void test_only_the_holder_enters_or_releases(void)
{
    duneos_captured_state_t s;
    fresh(&s);
    CHECK_INT(duneos_captured_enter(&s, A, NULL, &env_a), -EPERM);
    CHECK(!duneos_captured_is(&s, A));
    run_a(&s);
    CHECK_INT(duneos_captured_enter(&s, B, NULL, &env_b), -EPERM);
    duneos_captured_release(&s, B);
    duneos_captured_leave(&s, B);
    CHECK(s.owner == A);
    CHECK(duneos_captured_is(&s, A));
    CHECK(s.checkpoint == &env_a);
}

static void test_code_table_overflow_evicts(void)
{
    duneos_captured_state_t s;
    fresh(&s);
    int tasks[DUNEOS_CAPTURED_CODE_SLOTS + 2];
    for (int i = 0; i < DUNEOS_CAPTURED_CODE_SLOTS + 2; i++) {
        void *t = &tasks[i];
        CHECK_INT(duneos_captured_acquire(&s, t, true), 0);
        CHECK_INT(duneos_captured_enter(&s, t, NULL, &env_a), 0);
        duneos_captured_exit(&s, t, 100 + i);
        duneos_captured_leave(&s, t);
        duneos_captured_release(&s, t);
    }
    /* The newest ones are kept; the two oldest were evicted. */
    for (int i = 2; i < DUNEOS_CAPTURED_CODE_SLOTS + 2; i++)
        CHECK_INT(duneos_captured_last_code(&s, &tasks[i]), 100 + i);
    CHECK_INT(duneos_captured_last_code(&s, &tasks[0]), 0);
    CHECK_INT(duneos_captured_last_code(&s, &tasks[1]), 0);
}

/* A task that runs again refreshes its entry: the next newcomer evicts the
 * least recently written one, never the code a shell is about to read. */
static void test_rerun_is_not_evicted(void)
{
    duneos_captured_state_t s;
    fresh(&s);
    int tasks[DUNEOS_CAPTURED_CODE_SLOTS + 1];
    for (int i = 0; i < DUNEOS_CAPTURED_CODE_SLOTS; i++) {
        void *t = &tasks[i];
        CHECK_INT(duneos_captured_acquire(&s, t, true), 0);
        CHECK_INT(duneos_captured_enter(&s, t, NULL, &env_a), 0);
        duneos_captured_exit(&s, t, 10 + i);
        duneos_captured_leave(&s, t);
        duneos_captured_release(&s, t);
    }
    void *t0 = &tasks[0];
    void *t6 = &tasks[DUNEOS_CAPTURED_CODE_SLOTS];
    CHECK_INT(duneos_captured_acquire(&s, t0, true), 0);
    CHECK_INT(duneos_captured_enter(&s, t0, NULL, &env_a), 0);
    duneos_captured_exit(&s, t0, 42);
    duneos_captured_leave(&s, t0);
    duneos_captured_release(&s, t0);

    CHECK_INT(duneos_captured_acquire(&s, t6, true), 0);
    CHECK_INT(duneos_captured_enter(&s, t6, NULL, &env_b), 0);
    duneos_captured_exit(&s, t6, 99);
    duneos_captured_leave(&s, t6);
    duneos_captured_release(&s, t6);

    CHECK_INT(duneos_captured_last_code(&s, t0), 42);
    CHECK_INT(duneos_captured_last_code(&s, t6), 99);
    CHECK_INT(duneos_captured_last_code(&s, &tasks[1]), 0);
    for (int i = 2; i < DUNEOS_CAPTURED_CODE_SLOTS; i++)
        CHECK_INT(duneos_captured_last_code(&s, &tasks[i]), 10 + i);
}

/* SUP-02: only a slot task may hold the run, so a thread can never die
 * holding it out of the reap's reach. */
static void test_non_slot_acquire_is_refused(void)
{
    duneos_captured_state_t s, before;
    fresh(&s);
    memcpy(&before, &s, sizeof(s));
    CHECK_INT(duneos_captured_acquire(&s, C, false), -EPERM);
    CHECK(memcmp(&s, &before, sizeof(s)) == 0);
    CHECK(-EPERM != -EBUSY && -EPERM != -EDEADLK);
    run_a(&s);
    CHECK(duneos_captured_is(&s, A));

    /* Refused while a slot task holds the run, too: not reported as busy. */
    memcpy(&before, &s, sizeof(s));
    CHECK_INT(duneos_captured_acquire(&s, C, false), -EPERM);
    CHECK(memcmp(&s, &before, sizeof(s)) == 0);
    duneos_captured_leave(&s, A);
    duneos_captured_release(&s, A);
    CHECK_INT(duneos_captured_acquire(&s, B, true), 0);
}

/* SHELL-02: the run closes what it opened, not what the shell held before. */
static void test_fd_snapshot_and_leaked(void)
{
    duneos_captured_state_t s;
    fresh(&s);
    CHECK(duneos_captured_fd_leaked(&s, A, ~0ULL) == 0);
    run_a(&s);
    duneos_captured_fd_snapshot(&s, A, (1ULL << 3) | (1ULL << 5));
    duneos_captured_fd_snapshot(&s, B, 0);
    CHECK(duneos_captured_fd_leaked(&s, A, (1ULL << 3) | (1ULL << 5)) == 0);
    CHECK(duneos_captured_fd_leaked(&s, A, (1ULL << 3) | (1ULL << 4) | (1ULL << 9))
          == ((1ULL << 4) | (1ULL << 9)));
    CHECK(duneos_captured_fd_leaked(&s, A, 7) == 0);
    CHECK(duneos_captured_fd_leaked(&s, B, ~0ULL) == 0);
    duneos_captured_leave(&s, A);
    CHECK(duneos_captured_fd_leaked(&s, A, ~0ULL) == 0);
    CHECK(s.fd_base == 0);
}

static int s_closed[64], s_nclosed;
static void record_close(int fd) { s_closed[s_nclosed++] = fd; }

static void test_fd_close_skips_stdio_and_counts(void)
{
    s_nclosed = 0;
    CHECK_INT(duneos_captured_fd_close(0, record_close), 0);
    CHECK_INT(duneos_captured_fd_close(7 | (1ULL << 4) | (1ULL << 9) | (1ULL << 63), record_close), 3);
    CHECK_INT(s_nclosed, 3);
    CHECK_INT(s_closed[0], 4);
    CHECK_INT(s_closed[1], 9);
    CHECK_INT(s_closed[2], 63);
}

int main(void)
{
    test_only_the_runner_is_captured();
    test_leave_ends_capture();
    test_busy_and_nested_differ();
    test_reap_frees_everything();
    test_reap_drops_the_dead_task_code();
    test_exit_code_is_per_task();
    test_only_the_holder_enters_or_releases();
    test_code_table_overflow_evicts();
    test_rerun_is_not_evicted();
    test_non_slot_acquire_is_refused();
    test_fd_snapshot_and_leaked();
    test_fd_close_skips_stdio_and_counts();
    return t_report("test_captured_state");
}
