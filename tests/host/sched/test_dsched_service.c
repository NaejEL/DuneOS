/* AC8 (SPEC-SCHED-01): software timers and the timer-service task: one-shot, reload, stop, re-arm, a timer
 * stopped while it expires on another core, a period missed because every core was busy. */
#include "sched_s2.h"

typedef struct {
    uint64_t at[16];
    unsigned n;
    bool svc_ok;
    bool irq_seen;
} rec_t;

static void rec_cb(void *a)
{
    rec_t *r = a;
    if (r->n < 16) {
        r->at[r->n] = sim_now();
    }
    r->n++;
    r->svc_ok = r->svc_ok && dsched_current() == &s2_svc;
    r->irq_seen = r->irq_seen || dsched_port_in_irq();
}

static dsched_timer_t tm;
static rec_t rec;

static void rec_reset(void)
{
    memset(&rec, 0, sizeof rec);
    rec.svc_ok = true;
    dsched_timer_init(&tm, rec_cb, &rec);
}

/* --- One-shot ------------------------------------------------------------------------------- */

static void oneshot_main(void *a)
{
    (void)a;
    CHECK(!dsched_timer_active(&tm));
    CHECK_INT(dsched_timer_start(&tm, 1000, 0), 0);
    CHECK(dsched_timer_active(&tm));
    dsched_sleep_us(500);
    CHECK_INT(rec.n, 0);
    dsched_sleep_us(700);
    CHECK_INT(rec.n, 1);
    CHECK(!dsched_timer_active(&tm));
}

static void test_a_one_shot_timer_fires_once_in_the_service_task(void)
{
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        s2_begin(seed);
        rec_reset();
        s2_spawn("t", oneshot_main, NULL, 10, LAST_CORE);
        sim_finish(10000);
        CHECK_INT(rec.n, 1);
        CHECK_INT(rec.at[0], 1000);
        CHECK(rec.svc_ok);
        CHECK(!rec.irq_seen);
    }
}

/* --- Reload, stop, re-arm --------------------------------------------------------------------- */

static void reload_main(void *a)
{
    (void)a;
    CHECK_INT(dsched_timer_start(&tm, 1000, 1000), 0);
    dsched_sleep_us(5500);
    CHECK(dsched_timer_active(&tm));
    CHECK_INT(dsched_timer_stop(&tm), 0);
    CHECK(!dsched_timer_active(&tm));
    CHECK_INT(dsched_timer_stop(&tm), 0);
}

static void test_a_periodic_timer_repeats_until_it_is_stopped(void)
{
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        s2_begin(seed);
        rec_reset();
        s2_spawn("t", reload_main, NULL, 10, 0);
        sim_finish(20000);
        CHECK_INT(rec.n, 5);
        for (unsigned i = 0; i < rec.n && i < 5; i++) {
            CHECK_INT(rec.at[i], 1000 * (i + 1));
        }
        CHECK(rec.svc_ok);
    }
}

static void stop_main(void *a)
{
    (void)a;
    CHECK_INT(dsched_timer_start(&tm, 1000, 0), 0);
    dsched_sleep_us(500);
    CHECK_INT(dsched_timer_stop(&tm), 0);
    CHECK(!dsched_timer_active(&tm));
}

static void test_a_timer_stopped_before_it_expires_never_fires(void)
{
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        s2_begin(seed);
        rec_reset();
        s2_spawn("t", stop_main, NULL, 10, 0);
        sim_finish(10000);
        CHECK_INT(rec.n, 0);
    }
}

static void rearm_main(void *a)
{
    (void)a;
    CHECK_INT(dsched_timer_start(&tm, 1000, 0), 0);
    dsched_sleep_us(500);
    CHECK_INT(dsched_timer_start(&tm, 1000, 0), 0);
    dsched_sleep_until_us(1200 + 500);
    CHECK_INT(rec.n, 1);
    CHECK_INT(dsched_timer_start(&tm, 500, 0), 0);
    dsched_sleep_until_us(1800);
    CHECK_INT(dsched_timer_stop(&tm), 0);
    CHECK_INT(dsched_timer_start(&tm, 100, 250), 0);
}

static void test_a_timer_is_armed_again_by_a_start_and_after_a_stop(void)
{
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        s2_begin(seed);
        rec_reset();
        s2_spawn("t", rearm_main, NULL, 10, 0);
        sim_finish(2500);
        /* 1500: the first start was replaced; the start at 1700 was stopped at 1800; then 1900 and every 250 */
        static const uint64_t want[] = { 1500, 1900, 2150, 2400 };
        CHECK_INT(rec.n, 4);
        for (unsigned i = 0; i < rec.n && i < 4; i++) {
            CHECK_INT(rec.at[i], want[i]);
        }
    }
}

/* --- A callback may stop or restart its own timer ----------------------------------------------- */

static dsched_timer_t self_tm;
static int self_n;

static void self_cb(void *a)
{
    (void)a;
    if (++self_n == 3) {
        CHECK_INT(dsched_timer_stop(&self_tm), 0);
    }
}

static void self_main(void *a)
{
    (void)a;
    dsched_timer_init(&self_tm, self_cb, NULL);
    CHECK_INT(dsched_timer_start(&self_tm, 100, 100), 0);
}

static void test_a_callback_can_stop_its_own_periodic_timer(void)
{
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        self_n = 0;
        s2_begin(seed);
        s2_spawn("t", self_main, NULL, 10, 0);
        sim_finish(5000);
        CHECK_INT(self_n, 3);
    }
}

/* --- Several timers fire in the order of their deadlines -------------------------------------- */

#define NT 10

static struct {
    dsched_timer_t t[NT];
    int id[NT];
    uint64_t delay[NT];
    seq_t s;
} M;

static void many_cb(void *a)
{
    seq_add(&M.s, *(int *)a);
}

static void many_main(void *a)
{
    (void)a;
    for (int i = 0; i < NT; i++) {
        dsched_timer_init(&M.t[i], many_cb, &M.id[i]);
        CHECK_INT(dsched_timer_start(&M.t[i], M.delay[i], 0), 0);
    }
}

static void test_timers_fire_in_deadline_order_at_their_time(void)
{
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        memset(&M, 0, sizeof M);
        uint32_t x = seed * 2654435761u;
        for (int i = 0; i < NT; i++) {
            x = x * 1664525u + 1013904223u;
            M.id[i] = i;
            M.delay[i] = 100u + 50u * ((x >> 16) % 8u);
        }
        s2_begin(seed);
        s2_spawn("t", many_main, NULL, 10, 0);
        sim_finish(10000);
        CHECK_INT(M.s.n, NT);
        int want[NT];
        int n = 0;
        for (uint64_t d = 100; d <= 500; d += 50) {
            for (int i = 0; i < NT; i++) {
                if (M.delay[i] == d) {
                    want[n++] = i;
                }
            }
        }
        for (unsigned i = 0; i < M.s.n && i < NT; i++) {
            CHECK_INT(M.s.v[i], want[i]);
            CHECK_INT(M.s.at[i], M.delay[want[i]]);
        }
    }
}

/* --- Started from an interrupt -------------------------------------------------------------- */

static void irq_start(void *a)
{
    (void)a;
    CHECK_INT(dsched_timer_start(&tm, 300, 0), 0);
}

static void test_a_timer_can_be_started_from_an_interrupt(void)
{
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        s2_begin(seed);
        rec_reset();
        sim_at(700, LAST_CORE, irq_start, NULL);
        sim_finish(5000);
        CHECK_INT(rec.n, 1);
        CHECK_INT(rec.at[0], 1000);
        CHECK(rec.svc_ok);
    }
}

/* --- A callback that wakes a task ------------------------------------------------------------ */

static dsched_sem_t cb_sem;
static uint64_t cb_woke_at;

static void sem_cb(void *a)
{
    (void)a;
    CHECK_INT(dsched_sem_give(&cb_sem, NULL), 0);
}

static void cb_waiter(void *a)
{
    (void)a;
    dsched_timer_init(&tm, sem_cb, NULL);
    CHECK_INT(dsched_timer_start(&tm, 800, 0), 0);
    CHECK_INT(dsched_sem_take(&cb_sem, DSCHED_FOREVER), 0);
    cb_woke_at = sim_now();
}

static void test_a_callback_may_call_the_scheduler(void)
{
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        cb_woke_at = 0;
        s2_begin(seed);
        dsched_sem_init(&cb_sem, 1, 0);
        s2_spawn("w", cb_waiter, NULL, 10, LAST_CORE);
        sim_finish(5000);
        CHECK_INT(cb_woke_at, 800);
    }
}

/* --- A timer stopped while it expires, on another core ----------------------------------------- */

#define EXPIRY 1000u

static struct {
    dsched_timer_t t;
    volatile int fired;
    volatile int in_cb;
    int fired_at_stop;
    uint8_t claimed_at_stop;
    bool in_cb_at_stop;
    int64_t stop_offset;
} R;

static void race_cb(void *a)
{
    (void)a;
    R.in_cb = 1;
    R.fired++;
    sim_work(5);
    R.in_cb = 0;
}

static void race_starter(void *a)
{
    (void)a;
    CHECK_INT(dsched_timer_start(&R.t, EXPIRY, 0), 0);
}

static void race_stopper(void *a)
{
    (void)a;
    dsched_sleep_until_us((uint64_t)((int64_t)EXPIRY + R.stop_offset));
    CHECK_INT(dsched_timer_stop(&R.t), 0);
    R.fired_at_stop = R.fired;
    R.claimed_at_stop = R.t.tq.spare;
    R.in_cb_at_stop = R.in_cb != 0;
}

static void test_a_stopped_timer_does_not_fire_afterwards_whichever_core_it_was_on(void)
{
    for (int64_t off = -3; off <= 3; off++) {
        for (uint32_t seed = 1; seed <= 12 * SEEDS; seed++) {
            memset(&R, 0, sizeof R);
            R.stop_offset = off;
            s2_begin(seed);
            dsched_timer_init(&R.t, race_cb, NULL);
            s2_spawn("a", race_starter, NULL, 10, 0);
            s2_spawn("b", race_stopper, NULL, 10, LAST_CORE);
            sim_finish(5000);
            /* a callback already claimed by the service when the stop returned is "already running" */
            int allowed = (R.claimed_at_stop != 0 && !R.in_cb_at_stop) ? 1 : 0;
            CHECK(R.fired <= R.fired_at_stop + allowed);
            CHECK(R.fired <= 1);
            if (off < 0) {
                CHECK_INT(R.fired, 0);
            }
            if (off > 0) {
                CHECK_INT(R.fired, 1);
            }
        }
    }
}

/* --- Stopped while it waits for the service, or from another core before it expires ------------- */

static uint64_t hog_us = 5000;
static void hog_main(void *a);

static void hog_starter(void *a)
{
    (void)a;
    CHECK_INT(dsched_timer_start(&tm, 1000, 0), 0);
}

static void hog_stopper(void *a)
{
    (void)a;
    dsched_sleep_until_us(3000);
    CHECK(tm.tq.state == DSCHED_TQ_FIRED);
    CHECK(dsched_timer_active(&tm));
    CHECK_INT(dsched_timer_stop(&tm), 0);
    CHECK(!dsched_timer_active(&tm));
    CHECK(dsched_list_empty(&dsched_g.fired));
}

static void test_a_timer_that_expired_but_did_not_run_yet_is_recalled_by_stop(void)
{
    hog_us = 5000;
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        s2_begin(seed);
        rec_reset();
        s2_spawn("start", hog_starter, NULL, 70, 0);
        for (int c = 0; c < NC; c++) {
            s2_spawn("hog", hog_main, NULL, 60, c);
        }
        s2_spawn("stop", hog_stopper, NULL, 80, LAST_CORE);
        sim_finish(20000);
        CHECK_INT(rec.n, 0);
    }
}

static void remote_stopper(void *a)
{
    (void)a;
    dsched_sleep_until_us(500);
    CHECK(tm.tq.state == DSCHED_TQ_ARMED);
    CHECK_INT(dsched_timer_stop(&tm), 0);
    CHECK(dsched_list_empty(&dsched_core(0)->tq));
}

static void test_a_timer_armed_on_another_core_is_stopped_from_here(void)
{
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        s2_begin(seed);
        rec_reset();
        s2_spawn("start", hog_starter, NULL, 10, 0);
        s2_spawn("stop", remote_stopper, NULL, 10, LAST_CORE);
        sim_finish(5000);
        CHECK_INT(rec.n, 0);
    }
}

/* --- Periods missed while nothing could run are skipped, not repeated --------------------------- */

static void hog_main(void *a)
{
    (void)a;
    sim_work(hog_us);
}

static void miss_starter(void *a)
{
    (void)a;
    CHECK_INT(dsched_timer_start(&tm, 1000, 1000), 0);
}

static void test_missed_periods_are_skipped_not_repeated(void)
{
    hog_us = 10500;
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        s2_begin(seed);
        rec_reset();
        s2_spawn("start", miss_starter, NULL, 70, 0);
        for (int c = 0; c < NC; c++) {
            s2_spawn("hog", hog_main, NULL, 60, c);
        }
        sim_finish(14500);
        CHECK_INT(rec.n, 5);
        static const uint64_t want[5] = { 10500, 11000, 12000, 13000, 14000 };
        for (unsigned i = 0; i < rec.n && i < 5; i++) {
            CHECK_INT(rec.at[i], want[i]);
        }
    }
}

int main(void)
{
    test_a_one_shot_timer_fires_once_in_the_service_task();
    test_a_periodic_timer_repeats_until_it_is_stopped();
    test_a_timer_stopped_before_it_expires_never_fires();
    test_a_timer_is_armed_again_by_a_start_and_after_a_stop();
    test_a_callback_can_stop_its_own_periodic_timer();
    test_timers_fire_in_deadline_order_at_their_time();
    test_a_timer_can_be_started_from_an_interrupt();
    test_a_callback_may_call_the_scheduler();
    test_a_stopped_timer_does_not_fire_afterwards_whichever_core_it_was_on();
    test_a_timer_that_expired_but_did_not_run_yet_is_recalled_by_stop();
    test_a_timer_armed_on_another_core_is_stopped_from_here();
    test_missed_periods_are_skipped_not_repeated();
    return t_report("test_dsched_service");
}
