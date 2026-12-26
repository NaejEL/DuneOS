/* AC4 (SPEC-SCHED-01): suspend, resume and delete of a task in each state, and self-delete.
 * The victim's counters live in the test, not in its block, so a stopped task is seen to stand still
 * while its own storage is poisoned and checked by the simulator after every action. */
#include "sched_test.h"

typedef enum { K_READY, K_RUNNING_OTHER_CORE, K_BLOCKED, K_BLOCKED_TIMEOUT, K_SLEEPING, K_SUSPENDED, K_COUNT } kind_t;
typedef enum { A_SUSPEND, A_DELETE } act_t;

static const char *const kname[] = { "ready", "running on another core", "blocked", "blocked with a timeout", "sleeping", "suspended" };

static struct {
    volatile uint64_t progress;
    volatile int stage;
    volatile int flag;
    dsched_waitq_t wq;
    dsched_task_t *victim;
    kind_t kind;
    act_t act;
    bool done;
    uint64_t frozen_at;
    bool off_core_on_return;
    bool state_ok;
    bool not_woken;
    bool resumed_ok;
    bool slot_reused;
} G;

static void victim_main(void *a)
{
    (void)a;
    switch (G.kind) {
    case K_READY:
    case K_RUNNING_OTHER_CORE:
        for (;;) {
            G.progress++;
            sim_work(100);
        }
    case K_SLEEPING:
        for (;;) {
            G.progress++;
            dsched_sleep_us(500);
        }
    case K_SUSPENDED:
        G.stage = 1;
        dsched_task_suspend(NULL);
        for (;;) {
            G.progress++;
            sim_work(100);
        }
    default:
        break;
    }
    G.stage = 1;
    for (;;) {
        dsched_irq_t s = dsched_lock();
        if (G.flag) {
            dsched_unlock(s);
            break;
        }
        dsched_block_locked(dsched_g.core[dsched_this_core()].cur, &G.wq, DSCHED_WK_OBJ,
                            G.kind == K_BLOCKED_TIMEOUT ? sim_now() + 10000u : DSCHED_FOREVER);
        dsched_unlock(s);
    }
    G.stage = 2;
    for (;;) {
        G.progress++;
        sim_work(100);
    }
}

static void hog_main(void *a)
{
    (void)a;
    sim_work(100000000u);
}

static void newcomer(void *a)
{
    (void)a;
    G.slot_reused = true;
}

static void controller(void *a)
{
    (void)a;
    dsched_sleep_us(2000);
    dsched_task_t *v = G.victim;
    if (G.act == A_SUSPEND) {
        CHECK_INT(dsched_task_suspend(v), 0);
        dsched_irq_t s = dsched_lock();
        G.off_core_on_return = v->on_core == 0u;
        G.state_ok = v->state == DSCHED_ST_SUSPENDED;
        bool woken = dsched_wake_locked(v, DSCHED_WAKE_EVENT, NULL);
        G.not_woken = !woken;
        dsched_unlock(s);
        G.frozen_at = G.progress;
        CHECK_INT(dsched_task_suspend(v), 0);
        dsched_sleep_us(5000);
        CHECK(G.progress == G.frozen_at);
        G.flag = 1;
        dsched_task_resume(v);
        dsched_task_resume(v);
        dsched_sleep_us(5000);
        if (G.kind == K_BLOCKED || G.kind == K_BLOCKED_TIMEOUT) {
            G.resumed_ok = G.stage == 2;
        } else if (G.kind == K_READY) {
            G.resumed_ok = true;
        } else {
            G.resumed_ok = G.progress > G.frozen_at;
        }
    } else {
        CHECK_INT(dsched_task_delete(v), 0);
        CHECK_INT(v->state, DSCHED_ST_FREE);
        CHECK_INT(v->on_core, 0);
        sim_poison(v);
        G.frozen_at = G.progress;
        dsched_task_t *n = sim_spawn("new", newcomer, NULL, 40, DSCHED_FIFO, 0);
        CHECK(n != NULL);
        dsched_sleep_us(15000);
        CHECK(G.progress == G.frozen_at);
        G.resumed_ok = true;
    }
    G.done = true;
}

static void run_case(kind_t k, act_t act, uint32_t seed)
{
    memset(&G, 0, sizeof G);
    dsched_waitq_init(&G.wq);
    G.kind = k;
    G.act = act;
    sim_begin(seed, NULL);
    int vcore = 0;
    uint8_t vlevel = 10;
    if (k == K_RUNNING_OTHER_CORE) {
        vcore = NC > 1 ? 1 : 0;
    } else if (k == K_READY) {
        vlevel = 5;
        sim_spawn("hog", hog_main, NULL, 20, DSCHED_FIFO, 0);
    }
    G.victim = sim_spawn("victim", victim_main, NULL, vlevel, DSCHED_FIFO, vcore);
    CHECK(G.victim != NULL);
    dsched_task_t *ctl = sim_spawn("ctl", controller, NULL, 31, DSCHED_FIFO, 0);
    CHECK(ctl != NULL);
    sim_finish(60000);
    if (!G.done) {
        fprintf(stderr, "  case %s/%s seed %u did not finish\n", kname[k], act == A_SUSPEND ? "suspend" : "delete", seed);
    }
    CHECK(G.done);
    CHECK(G.resumed_ok);
    if (act == A_SUSPEND) {
        CHECK(G.off_core_on_return);
        CHECK(G.state_ok);
        CHECK(G.not_woken);
    } else {
        CHECK(G.slot_reused);
    }
}

static void test_suspend_resume_and_delete_in_every_state(void)
{
    for (int k = 0; k < K_COUNT; k++) {
#if NC == 1
        if (k == K_RUNNING_OTHER_CORE) {
            continue;
        }
#endif
        for (int act = 0; act < 2; act++) {
            for (uint32_t seed = 1; seed <= 8; seed++) {
                run_case((kind_t)k, (act_t)act, seed);
            }
        }
    }
}

static int dead_count;
static dsched_task_t *dead_last;

static void on_dead(dsched_task_t *t)
{
    dead_count++;
    dead_last = t;
}

static void ends_by_exit(void *a)
{
    (void)a;
    sim_work(100);
    dsched_task_exit();
}

static void ends_by_return(void *a)
{
    (void)a;
}

static void test_a_task_that_ends_hands_its_storage_back_once(void)
{
    static const dsched_hooks_t h = { .task_dead = on_dead };
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        dead_count = 0;
        dead_last = NULL;
        sim_cfg_t c;
        memset(&c, 0, sizeof c);
        c.seed = seed;
        c.hooks = &h;
        c.reaper_period_us = 1000;
        sim_reset(&c);
        dsched_task_t *a = sim_spawn("exit", ends_by_exit, NULL, 10, DSCHED_FIFO, DSCHED_CORE_ANY);
        dsched_task_t *b = sim_spawn("ret", ends_by_return, NULL, 12, DSCHED_FIFO, 0);
        sim_finish(10000);
        CHECK_INT(dead_count, 2);
        CHECK(a != NULL && b != NULL);
        CHECK(dead_last == a || dead_last == b);
    }
}

static struct { dsched_task_t *v; int through; } W;

static void window_victim(void *a)
{
    (void)a;
    dsched_irq_t s = dsched_lock();
    dsched_task_t *t = dsched_current();
    t->state = DSCHED_ST_SUSPENDED;
    dsched_block_locked(t, NULL, DSCHED_WK_NONE, DSCHED_FOREVER);
    dsched_unlock(s);
    W.through = 1;
}

static void window_resumer(void *a)
{
    (void)a;
    dsched_sleep_us(500);
    dsched_task_resume(W.v);
}

static void test_a_stop_that_lands_between_irq_off_and_lock_does_not_panic(void)
{
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        sim_cfg_t c;
        memset(&c, 0, sizeof c);
        c.seed = seed;
        sim_reset(&c);
        W.through = 0;
        W.v = sim_spawn("v", window_victim, NULL, 10, DSCHED_FIFO, 0);
        sim_spawn("r", window_resumer, NULL, 12, DSCHED_FIFO, 0);
        sim_finish(10000);
        CHECK_INT(W.through, 1);
    }
}

int main(void)
{
    test_suspend_resume_and_delete_in_every_state();
    test_a_task_that_ends_hands_its_storage_back_once();
    test_a_stop_that_lands_between_irq_off_and_lock_does_not_panic();
    return t_report("test_dsched_task");
}
