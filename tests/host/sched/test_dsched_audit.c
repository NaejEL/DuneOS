/* The class defects of the independent review of 5b4102bd (REVIEW-1: 5, 6, 7, 8 and the unlocked reads).
 * Each case is the review's reproduction, in virtual time. */
#include "class_test.h"

#define LC ((int)NC - 1)

static dsched_task_t *sp(const char *n, void (*f)(void *), void *a, uint8_t lv, dsched_policy_t p, int core)
{
    dsched_task_t *t = sim_spawn(n, f, a, lv, p, core);
    CHECK(t != NULL);
    return t;
}

static dsched_task_t *sp_hard(const char *n, void (*f)(void *), uint8_t lv, uint32_t budget, uint32_t period, int core)
{
    dsched_task_cfg_t c = cfg_of(n, f, NULL, lv, DSCHED_FIFO, core);
    c.budget_us = budget;
    c.period_us = period;
    dsched_task_t *t = sim_spawn_cfg(&c);
    CHECK(t != NULL);
    return t;
}

/* --- 5: the end of the window is seen wherever the demoted task is ---------------------------------- */

static dsched_mutex_t  n_mx;
static uint64_t        n_ran;

static void n_hard(void *a)
{
    (void)a;
    dsched_mutex_lock(&n_mx, DSCHED_FOREVER);
    sim_work(2100);
    n_ran = 0;
    sim_work(100);
    n_ran = sim_now();
    dsched_mutex_unlock(&n_mx);
}

static void n_waiter(void *a)
{
    (void)a;
    dsched_sleep_us(1000);
    dsched_mutex_lock(&n_mx, DSCHED_FOREVER);
}

static void n_hog(void *a)
{
    (void)a;
    dsched_sleep_until_us(2050);
    sim_work(1000000);
}

static void test_a_demoted_task_with_an_inherited_level_is_promoted_when_its_window_ends(void)
{
    sim_begin(1, NULL);
    dsched_mutex_init(&n_mx, false);
    n_ran = 0;
    sp_hard("hard", n_hard, 80, 2000, 10000, 0);
    sp("waiter", n_waiter, NULL, 10, DSCHED_FIFO, LC);
    sp("hog", n_hog, NULL, 20, DSCHED_FIFO, 0);
    sim_finish(2000000);
    CHECK(n_ran != 0u);
    CHECK(n_ran >= 10000u && n_ran < 10500u);
    if (n_ran >= 10500u) {
        fprintf(stderr, "  hard task with an inherited level ran its last 100 us at %llu us, window ends at 10000\n",
                (unsigned long long)n_ran);
    }
}

static dsched_mutex_t  i_mx;
static uint64_t        i_got;

static void i_low(void *a)
{
    (void)a;
    dsched_mutex_lock(&i_mx, DSCHED_FOREVER);
    dsched_sleep_until_us(3000);
    sim_work(500);
    dsched_mutex_unlock(&i_mx);
}

static void i_mid(void *a)
{
    (void)a;
    dsched_sleep_until_us(2900);
    sim_work(2000000);
}

static void i_hard(void *a)
{
    (void)a;
    dsched_sleep_until_us(100);
    sim_work(2400);
    dsched_mutex_lock(&i_mx, DSCHED_FOREVER);
    i_got = sim_now();
}

static void test_a_demoted_task_waiting_for_a_mutex_is_raised_and_raises_its_owner_when_its_window_ends(void)
{
    sim_begin(1, NULL);
    dsched_mutex_init(&i_mx, false);
    i_got = 0;
    dsched_task_t *h = sp_hard("hard", i_hard, 80, 2000, 10000, 0);
    sp("low", i_low, NULL, DSCHED_LEVEL_ORDINARY, DSCHED_ORDINARY, 0);
    sp("mid", i_mid, NULL, 5, DSCHED_FIFO, 0);
    sim_finish(1000000);
    CHECK(i_got >= 10000u && i_got < 11000u);
    if (i_got < 10000u || i_got >= 11000u) {
        fprintf(stderr, "  hard task got the mutex at %llu us, window ends at 10000\n", (unsigned long long)i_got);
    }
    CHECK_INT(dsched_task_overruns(h), 1);
}

/* --- 6: a task in a wait list never changes level without being sorted again ---------------------- */

static dsched_mutex_t  j_mx;

static void j_own(void *a)
{
    (void)a;
    dsched_mutex_lock(&j_mx, DSCHED_FOREVER);
    dsched_sleep_us(100000);
    dsched_mutex_unlock(&j_mx);
}

static void j_waiter(void *a)
{
    (void)a;
    dsched_sleep_us(50);
    dsched_mutex_lock(&j_mx, DSCHED_FOREVER);
}

/* Parks the way dsched_mutex_lock() does, then lets the window end before the switch: the simulator takes
 * no time between the block and the switch, so the end is brought forward by hand. */
static void j_hard(void *a)
{
    (void)a;
    sim_work(2400);
    dsched_irq_t s = dsched_lock();
    dsched_task_t *self = dsched_current();
    dsched_block_locked(self, &j_mx.wq, DSCHED_WK_MUTEX, DSCHED_FOREVER);
    self->cls.window_end_us = (uint32_t)dsched_port_now_us();
    self->cls.window_end_hi = (uint16_t)(dsched_port_now_us() >> 32);
    dsched_unlock(s);
    dsched_sleep_us(100000);
}

static void test_a_window_that_ends_between_the_block_and_the_switch_never_changes_a_listed_level(void)
{
    sim_begin(1, NULL);
    dsched_mutex_init(&j_mx, false);
    dsched_task_t *owner = sp("own", j_own, NULL, 3, DSCHED_FIFO, LC);
    sp("w", j_waiter, NULL, 4, DSCHED_FIFO, LC);
    dsched_task_t *hard = sp_hard("hard", j_hard, 80, 2000, 10000, 0);
    for (uint64_t t = 3000; t <= 90000; t += 1500) {
        sim_finish(t);
        const char *v = sim_check_invariants();
        CHECK(v == NULL);
        if (hard->state == DSCHED_ST_BLOCKED && hard->wait != NULL) {
            CHECK_INT(dsched_waitq_first(&j_mx.wq) == hard, hard->level >= 4u);
            CHECK(owner->inh >= hard->level);
        }
    }
    CHECK_INT(dsched_task_overruns(hard), 1);
}

/* --- 7: debt is limited as credit is ---------------------------------------------------------------- */

static dsched_sem_t    b_sem;
static uint64_t        b_asked;
static uint64_t        b_got;

static void b_shell(void *a)
{
    (void)a;
    for (int i = 0; i < 60; i++) {
        sim_work(1000000);
    }
    dsched_sem_take(&b_sem, DSCHED_FOREVER);
    b_got = sim_now();
}

static void b_app(void *a)
{
    (void)a;
    dsched_sleep_until_us(60500000);
    spin_main(NULL);
}

static void b_kick(void *a)
{
    (void)a;
    b_asked = sim_now();
    dsched_sem_give(&b_sem, NULL);
}

static void test_a_task_with_a_long_history_waits_about_a_slice_behind_a_new_one(void)
{
    sim_begin(1, NULL);
    dsched_sem_init(&b_sem, 1, 0);
    b_got = 0;
    sp("shell", b_shell, NULL, DSCHED_LEVEL_ORDINARY, DSCHED_ORDINARY, 0);
    sp("app", b_app, NULL, DSCHED_LEVEL_ORDINARY, DSCHED_ORDINARY, 0);
    sim_at(61000000, 0, b_kick, NULL);
    sim_finish(200000000);
    CHECK(b_got > b_asked);
    CHECK(b_got - b_asked <= 2u * DSCHED_SLICE_US);
    if (b_got - b_asked > 2u * DSCHED_SLICE_US) {
        fprintf(stderr, "  woken at %llu us, ran at %llu us\n", (unsigned long long)b_asked, (unsigned long long)b_got);
    }
}

/* --- 8: an "any" task is never left behind a busy core while another one idles ---------------------- */

static __attribute__((unused)) uint64_t        d_at;
static __attribute__((unused)) bool            d_end;

static void __attribute__((unused)) d_any(void *a)
{
    (void)a;
    sim_work(1000);
    d_end = true;
    d_at = sim_now();
}

static void __attribute__((unused)) d_hog(void *a)
{
    (void)a;
    dsched_sleep_until_us(500);
    sim_work(5000000);
}

static void __attribute__((unused)) d_first(void *a)
{
    (void)a;
    sim_work(200);
}

static void test_an_any_task_preempted_at_home_goes_to_an_idle_core(void)
{
#if NC > 1
    sim_begin(1, NULL);
    d_end = false;
    d_at = 0;
    for (int i = 0; i < LC; i++) {
        sp("first", d_first, NULL, 10, DSCHED_FIFO, i);
    }
    sp("any", d_any, NULL, 5, DSCHED_FIFO, DSCHED_CORE_ANY);
    sp("hog", d_hog, NULL, 20, DSCHED_FIFO, LC);
    sim_finish(8000000);
    CHECK(d_end);
    CHECK(d_at < 3000u);
    if (d_at >= 3000u) {
        fprintf(stderr, "  any task with 1 ms of work ended at %llu us\n", (unsigned long long)d_at);
    }
#endif
}

static __attribute__((unused)) dsched_sem_t    k_sem;
static __attribute__((unused)) uint64_t        k_done[2];

static void __attribute__((unused)) k_any(void *a)
{
    dsched_sem_take(&k_sem, DSCHED_FOREVER);
    sim_work(1000);
    k_done[(intptr_t)a] = sim_now();
    sim_work(3000000);
}

static void __attribute__((unused)) k_irq(void *a)
{
    (void)a;
    dsched_sem_give(&k_sem, NULL);
    dsched_sem_give(&k_sem, NULL);
}

static void test_two_wakes_in_a_row_reach_two_idle_cores(void)
{
#if NC > 2
    unsigned bad = 0;
    for (uint32_t s = 1; s <= 100; s++) {
        sim_begin(s, NULL);
        dsched_sem_init(&k_sem, 9, 0);
        k_done[0] = k_done[1] = 0;
        sp("a0", k_any, (void *)(intptr_t)0, 5, DSCHED_FIFO, DSCHED_CORE_ANY);
        sp("a1", k_any, (void *)(intptr_t)1, 5, DSCHED_FIFO, DSCHED_CORE_ANY);
        sp("hog", d_hog, NULL, 20, DSCHED_FIFO, LC);
        sim_at(2000, (unsigned)LC, k_irq, NULL);
        sim_run_until(1000000);
        CHECK(sim_violation() == NULL);
        if (k_done[0] == 0u || k_done[1] == 0u) {
            bad++;
        }
    }
    CHECK_INT(bad, 0);
#endif
}

/* The bala case: a hard task out of budget, woken from another core while a service of lower level
 * computes on its home core, is promoted at the end of its window, not two seconds later. */
static __attribute__((unused)) uint64_t        e_got;
static __attribute__((unused)) dsched_sem_t    e_sem;

static void __attribute__((unused)) e_hard(void *a)
{
    (void)a;
    sim_work(2500);
    dsched_sem_take(&e_sem, DSCHED_FOREVER);
    sim_work(10);
    e_got = sim_now();
}

static void __attribute__((unused)) e_service(void *a)
{
    (void)a;
    dsched_sleep_until_us(3000);
    sim_work(2000000);
}

static void __attribute__((unused)) e_give(void *a)
{
    (void)a;
    dsched_sem_give(&e_sem, NULL);
}

static void test_a_demoted_task_woken_from_another_core_is_promoted_at_the_end_of_its_window(void)
{
#if NC > 1
    sim_begin(1, NULL);
    dsched_sem_init(&e_sem, 1, 0);
    e_got = 0;
    sp_hard("hard", e_hard, 80, 2000, 10000, LC);
    sp("svc", e_service, NULL, 5, DSCHED_FIFO, LC);
    sim_at(4000, 0, e_give, NULL);
    sim_finish(3000000);
    CHECK(e_got >= 10000u && e_got < 10500u);
    if (e_got < 10000u || e_got >= 10500u) {
        fprintf(stderr, "  woken at 4000 us, window ends at 10000, ran at %llu us\n", (unsigned long long)e_got);
    }
#endif
}

/* --- The readings without the lock ------------------------------------------------------------------ */

static dsched_task_t  *r_task;
static unsigned        r_bad;

static void r_sample(void *a)
{
    (void)a;
    uint64_t total = 0;
    uint64_t c = dsched_task_consumed_us(r_task);
    total += c;
    for (unsigned k = 0; k < (unsigned)NC; k++) {
        uint64_t i = dsched_core_idle_us(k);
        if (i > sim_now()) {
            r_bad++;
        }
        total += i;
    }
    if (c > sim_now() || total > (uint64_t)NC * sim_now()) {
        r_bad++;
    }
}

static void test_the_readings_never_exceed_the_time_that_passed(void)
{
    sim_begin(1, NULL);
    r_bad = 0;
    r_task = sp("spin", spin_main, NULL, 10, DSCHED_FIFO, 0);
    for (unsigned i = 1; i <= 50; i++) {
        sim_at(i * 997u, 0, r_sample, NULL);
    }
    sim_finish(100000);
    CHECK_INT(r_bad, 0);
}

int main(void)
{
    test_a_demoted_task_with_an_inherited_level_is_promoted_when_its_window_ends();
    test_a_demoted_task_waiting_for_a_mutex_is_raised_and_raises_its_owner_when_its_window_ends();
    test_a_window_that_ends_between_the_block_and_the_switch_never_changes_a_listed_level();
    test_a_task_with_a_long_history_waits_about_a_slice_behind_a_new_one();
    test_an_any_task_preempted_at_home_goes_to_an_idle_core();
    test_two_wakes_in_a_row_reach_two_idle_cores();
    test_a_demoted_task_woken_from_another_core_is_promoted_at_the_end_of_its_window();
    test_the_readings_never_exceed_the_time_that_passed();
    return t_report("test_dsched_review") ? 1 : 0;
}
