/*
 * test_dsched_fuzz — random operations against the scheduler's invariants (REVIEW-2's fuzz, made ours).
 *
 *   test_dsched_fuzz_N [seeds [first]]    default 40 seeds from 1: what `make test` and CI run, a few seconds
 *   make -C tests/host sched-fuzz         thousands of seeds on 1, 2 and 4 cores, on demand
 *
 * Seven tasks (ordinary, soft real-time, hard) take and drop three mutexes, a semaphore pair and an event
 * group, sleep, yield and work, while a controller suspends and resumes them; the simulator picks the order
 * from the seed and half the seeds make kernel code take virtual time. Every failure prints its seed:
 * `test_dsched_fuzz_N 1 <seed>` runs it again. Beyond the simulator's invariants it checks that the level a
 * task inherits is the highest of its mutexes' first waiters and that a free mutex has no waiter.
 */
#include <stdio.h>
#include <stdlib.h>

#include "sched_test.h"

#define TASKS 7
#define LOOPS 400

static uint32_t op_rng;
static uint32_t pick_rng;
static dsched_mutex_t mx[3];
static dsched_sem_t sm[2];
static dsched_evgrp_t eg;
static dsched_task_t *tk[TASKS];
static const char *bad;

static unsigned rnd(unsigned n)
{
    op_rng = op_rng * 1103515245u + 12345u;
    return ((op_rng >> 16) & 0x7fffu) % n;
}

static const char *check_objects(void)
{
    for (int i = 0; i < TASKS; i++) {
        dsched_task_t *t = tk[i];
        if (t == NULL || t->state == DSCHED_ST_FREE) {
            continue;
        }
        uint8_t want = 0;
        for (dsched_mutex_t *x = t->held; x != NULL; x = x->next_held) {
            dsched_task_t *f = dsched_waitq_first(&x->wq);
            if (x->owner != t) {
                return "a held mutex names another owner";
            }
            if (f != NULL && f->level > want) {
                want = f->level;
            }
        }
        if (want != t->inh) {
            return "inherited level is not the highest waiter";
        }
        if (t->wait != NULL && (t->wait_kind & DSCHED_WK_HANDED) == 0u) {
            uint8_t last = 255;
            bool in = false;
            for (dsched_node_t *n = t->wait->head.next; n != &t->wait->head; n = n->next) {
                dsched_task_t *q = DSCHED_TASK_OF_LINK(n);
                if (q->level > last) {
                    return "a wait list is not ordered by level";
                }
                last = q->level;
                in = in || q == t;
            }
            if (!in) {
                return "a task names a wait list that does not hold it";
            }
        }
    }
    for (int i = 0; i < 2; i++) {
        if (sm[i].count > 0u && !dsched_waitq_empty(&sm[i].wq)) {
            return "a semaphore has a count and a waiter";
        }
    }
    for (int i = 0; i < 3; i++) {
        if (mx[i].depth == 0u && !dsched_waitq_empty(&mx[i].wq)) {
            return "a free mutex has waiters";
        }
    }
    return NULL;
}

static int chooser(unsigned n, const sim_action_t *acts, void *user)
{
    (void)acts;
    (void)user;
    if (!sim_lock_held() && bad == NULL) {
        bad = check_objects();
    }
    pick_rng = pick_rng * 1103515245u + 12345u;
    return n == 1u ? 0 : (int)(((pick_rng >> 16) & 0x7fffu) % n);
}

static void body(void *arg)
{
    (void)arg;
    for (int k = 0; k < LOOPS; k++) {
        switch (rnd(9)) {
        case 0:
        case 1:
        case 2: {
            unsigned i = rnd(3);
            if (dsched_mutex_lock(&mx[i], rnd(2) ? rnd(400) : DSCHED_FOREVER) == 0) {
                sim_work(rnd(60));
                if (i < 2u && rnd(2) != 0u && dsched_mutex_lock(&mx[i + 1u], rnd(300)) == 0) {
                    sim_work(rnd(40));
                    (void)dsched_mutex_unlock(&mx[i + 1u]);
                }
                if (rnd(3) == 0u) {
                    dsched_sleep_us(rnd(80));
                }
                (void)dsched_mutex_unlock(&mx[i]);
            }
            break;
        }
        case 3:
            (void)dsched_sem_give(&sm[rnd(2)], NULL);
            break;
        case 4:
            (void)dsched_sem_take(&sm[rnd(2)], rnd(300));
            break;
        case 5:
            (void)dsched_evgrp_set(&eg, 1u << rnd(4), NULL);
            break;
        case 6:
            (void)dsched_evgrp_wait(&eg, 1u + rnd(15), rnd(2) != 0u, rnd(2) != 0u, rnd(300), NULL);
            break;
        case 7:
            sim_work(rnd(300));
            break;
        default:
            if (rnd(2) != 0u) {
                dsched_yield();
            } else {
                dsched_sleep_us(rnd(100));
            }
        }
    }
    for (;;) {
        dsched_sleep_us(1000);
    }
}

static void controller(void *arg)
{
    (void)arg;
    for (int k = 0; k < 200; k++) {
        dsched_sleep_us(rnd(300));
        int i = (int)rnd(TASKS);
        (void)dsched_task_suspend(tk[i]);
        if (tk[i]->on_core != 0u) {
            bad = "suspend returned while the task still runs";
        }
        if (rnd(2) != 0u) {
            sim_work(rnd(100));
        }
        dsched_task_resume(tk[i]);
    }
}

static int run_seed(uint32_t seed, bool hard)
{
    sim_cfg_t k;
    memset(&k, 0, sizeof k);
    k.chooser = chooser;
    k.kernel_cost_us = seed & 1u;
    pick_rng = seed * 7919u;
    op_rng = seed * 104729u;
    bad = NULL;
    memset(tk, 0, sizeof tk);
    sim_reset(&k);
    for (int i = 0; i < 3; i++) {
        dsched_mutex_init(&mx[i], false);
    }
    for (int i = 0; i < 2; i++) {
        dsched_sem_init(&sm[i], 3, 0);
    }
    dsched_evgrp_init(&eg);
    for (int i = 0; i < TASKS; i++) {
        dsched_task_cfg_t g;
        memset(&g, 0, sizeof g);
        g.name = "t";
        g.entry = body;
        g.arg = (void *)(intptr_t)i;
        unsigned kind = rnd(4);
        if (kind == 0u) {
            g.level = DSCHED_LEVEL_ORDINARY;
            g.policy = DSCHED_ORDINARY;
            g.nice = (int8_t)((int)rnd(10) - 5);
        } else if (kind == 1u && hard) {
            g.level = (uint8_t)(DSCHED_LEVEL_HARD_MIN + rnd(8));
            g.policy = rnd(2) != 0u ? DSCHED_RR : DSCHED_FIFO;
            g.period_us = 2000u + rnd(3000);
            g.budget_us = 100u + rnd(700);
        } else {
            g.level = (uint8_t)(3u + rnd(8));
            g.policy = rnd(2) != 0u ? DSCHED_RR : DSCHED_FIFO;
        }
        g.core = (int)rnd(NC + 1u) - 1;
        tk[i] = sim_spawn_cfg(&g);
    }
    (void)sim_spawn("ctl", controller, NULL, 130, DSCHED_FIFO, 0);
    sim_stop_t st = sim_run_until(100000);
    const char *why = bad != NULL ? bad : sim_violation();
    if (why == NULL && st != SIM_STOP_TIME) {
        why = "the run did not reach its time limit";
    }
    if (why != NULL) {
        printf("FAIL %u cores, hard %d, seed %u: %s at %llu us\n", NC, hard ? 1 : 0, seed, why, (unsigned long long)sim_now());
        return 1;
    }
    return 0;
}

int main(int argc, char **argv)
{
    unsigned n = argc > 1 ? (unsigned)strtoul(argv[1], NULL, 10) : 40u;
    unsigned first = argc > 2 ? (unsigned)strtoul(argv[2], NULL, 10) : 1u;
    unsigned failing = 0;
    for (int hard = 0; hard < 2; hard++) {
        for (unsigned s = first; s < first + n; s++) {
            int bad_run = run_seed(s, hard != 0);
            CHECK(bad_run == 0);
            failing += (unsigned)bad_run;
        }
    }
    printf("test_dsched_fuzz: %u cores, %u seeds from %u, %u failing\n", NC, n, first, failing);
    return t_report("test_dsched_fuzz");
}
