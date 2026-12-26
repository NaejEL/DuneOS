/* AC9 (SPEC-SCHED-01): a wake made inside a critical section, itself nested in another, switches only at
 * the outermost exit. The sections are the OSAL's (the backend header over the port's interrupt mask). */
#include "sched_s2.h"

#include "duneos/osal.h"

static osal_spinlock_t la = OSAL_SPINLOCK_INIT, lb = OSAL_SPINLOCK_INIT;
static dsched_sem_t sem;
static seq_t S;
static bool hi_seen;

typedef enum { NEST_TWO_LOCKS, NEST_SAME_LOCK, NEST_SAFE_PAIR } nest_t;
static nest_t nest;

static void enter(osal_spinlock_t *l, bool safe)
{
    if (safe) {
        osal_critical_enter_safe(l);
    } else {
        osal_critical_enter(l);
    }
}

static void leave(osal_spinlock_t *l, bool safe)
{
    if (safe) {
        osal_critical_exit_safe(l);
    } else {
        osal_critical_exit(l);
    }
}

static void high_main(void *a)
{
    (void)a;
    CHECK_INT(dsched_sem_take(&sem, DSCHED_FOREVER), 0);
    seq_add(&S, 3);
}

static void low_main(void *a)
{
    (void)a;
    bool safe = nest == NEST_SAFE_PAIR;
    osal_spinlock_t *inner = nest == NEST_SAME_LOCK ? &la : &lb;
    enter(&la, false);
    enter(inner, safe);
    CHECK_INT(dsched_sem_give(&sem, &hi_seen), 0);
    seq_add(&S, 1);
    leave(inner, safe);
    seq_add(&S, 2);
    leave(&la, false);
    seq_add(&S, 4);
}

static void test_a_wake_inside_nested_sections_switches_at_the_outermost_exit(void)
{
    for (int n = NEST_TWO_LOCKS; n <= NEST_SAFE_PAIR; n++) {
        for (uint32_t seed = 1; seed <= SEEDS; seed++) {
            memset(&S, 0, sizeof S);
            memset(&la, 0, sizeof la);
            memset(&lb, 0, sizeof lb);
            hi_seen = false;
            nest = (nest_t)n;
            s2_begin(seed);
            dsched_sem_init(&sem, 1, 0);
            s2_spawn("h", high_main, NULL, 20, 0);
            s2_spawn("l", low_main, NULL, 10, 0);
            sim_finish(5000);
            static const int want[4] = { 1, 2, 3, 4 };
            CHECK_INT(S.n, 4);
            for (unsigned i = 0; i < S.n && i < 4; i++) {
                CHECK_INT(S.v[i], want[i]);
            }
            CHECK(hi_seen);
            CHECK_INT(la._count, 0);
            CHECK_INT(lb._count, 0);
        }
    }
}

/* The same wake, with no section around it, switches at once. */
static void plain_low(void *a)
{
    (void)a;
    CHECK_INT(dsched_sem_give(&sem, &hi_seen), 0);
    seq_add(&S, 2);
}

static void plain_high(void *a)
{
    (void)a;
    CHECK_INT(dsched_sem_take(&sem, DSCHED_FOREVER), 0);
    seq_add(&S, 1);
}

static void test_the_same_wake_outside_a_section_switches_at_once(void)
{
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        memset(&S, 0, sizeof S);
        s2_begin(seed);
        dsched_sem_init(&sem, 1, 0);
        s2_spawn("h", plain_high, NULL, 20, 0);
        s2_spawn("l", plain_low, NULL, 10, 0);
        sim_finish(5000);
        CHECK_INT(S.n, 2);
        CHECK_INT(S.v[0], 1);
        CHECK_INT(S.v[1], 2);
    }
}

int main(void)
{
    test_a_wake_inside_nested_sections_switches_at_the_outermost_exit();
    test_the_same_wake_outside_a_section_switches_at_once();
    return t_report("test_dsched_critical");
}
