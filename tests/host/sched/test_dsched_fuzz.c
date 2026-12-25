/* Random operations against the scheduler core and its invariants.
 *
 * Seven tasks of every class (ordinary, FIFO, RR, hard with a budget), on any core, take and give mutexes (two of
 * them nested), semaphores, an event group and a timer, sleep, yield and work; a controller stops, resumes and
 * deletes them at random and starts a new one in place of a deleted one. The simulator's invariants and the checks
 * below run at every step: the places of a task (I1), the order of the lists, the inherited level, a free mutex
 * has no waiter, a token and a waiter never exist together. Half of the seeds give kernel code a cost in virtual
 * time, which is what lets a window end, a timeout or a stop land inside a call, and half give the tasks budgets.
 *
 *   test_dsched_fuzz_N [seeds [first]]    default 5 seeds from 1 and the kept ones (every seed that found a fault once); prints one line per failing seed
 *
 * `make sched-fuzz` runs a long pass. The same seed gives the same run. */
#include <stdio.h>
#include <stdlib.h>

#include "sched_test.h"

#define NTASK 7u
#define NMTX 3u
#define NSEM 2u

static dsched_mutex_t mtx[NMTX];
static dsched_sem_t sem[NSEM];
static dsched_evgrp_t evg;
static dsched_timer_t tmr;
static dsched_task_t *tk[NTASK];
static dsched_task_t svc;
static uint8_t svc_stack[SIM_STACK_BYTES] __attribute__((aligned(16)));
static const char *bad;
static uint32_t rs;
static uint32_t cs;
static unsigned deleted;
static bool hard_on;

static unsigned rnd(unsigned n)
{
    rs = rs * 1103515245u + 12345u;
    return ((rs >> 16) & 0x7fffu) % n;
}

static const char *check_state(void)
{
    for (unsigned i = 0; i < NTASK; i++) {
        const dsched_task_t *t = tk[i];
        if (t == NULL || t->state == DSCHED_ST_FREE || t->state > DSCHED_ST_ZOMBIE) {
            continue;
        }
        uint8_t want = 0;
        for (const dsched_mutex_t *m = t->held; m != NULL; m = m->next_held) {
            const dsched_task_t *w = dsched_waitq_first(&m->wq);
            if (m->owner != t) {
                return "a task lists a mutex it does not own";
            }
            if (w != NULL && w->level > want) {
                want = w->level;
            }
        }
        if (want != t->inh) {
            return "inherited level is not the highest waiter";
        }
        if (t->wait != NULL && (t->wait_kind & DSCHED_WK_HANDED) == 0u) {
            uint8_t last = 255;
            bool in = false;
            for (const dsched_node_t *n = t->wait->head.next; n != &t->wait->head; n = n->next) {
                const dsched_task_t *q = DSCHED_TASK_OF_LINK(n);
                if (q->level > last) {
                    return "a wait list is not sorted";
                }
                last = q->level;
                in = in || q == t;
            }
            if (!in) {
                return "a task names a wait list that does not hold it";
            }
        }
        if (t->state == DSCHED_ST_SUSPENDED && dsched_node_linked(&t->link)) {
            return "a suspended task is in a list";
        }
    }
    for (unsigned i = 0; i < NSEM; i++) {
        if (sem[i].count > 0u && !dsched_waitq_empty(&sem[i].wq)) {
            return "a semaphore has a token and a waiter";
        }
    }
    for (unsigned i = 0; i < NMTX; i++) {
        if (mtx[i].depth == 0u && !dsched_waitq_empty(&mtx[i].wq)) {
            return "a free mutex has a waiter";
        }
    }
    return NULL;
}

static int choose(unsigned n, const sim_action_t *a, void *u)
{
    (void)a;
    (void)u;
    if (!sim_lock_held() && bad == NULL) {
        bad = check_state();
    }
    cs = cs * 1103515245u + 12345u;
    return n == 1u ? 0 : (int)(((cs >> 16) & 0x7fffu) % n);
}

static void tmr_cb(void *a)
{
    (void)a;
    dsched_sem_give(&sem[0], NULL);
}

static void body(void *a)
{
    (void)a;
    for (unsigned k = 0; k < 400u; k++) {
        switch (rnd(11)) {
        case 0:
        case 1:
        case 2: {
            unsigned i = rnd(NMTX);
            if (dsched_mutex_lock(&mtx[i], rnd(2) != 0u ? rnd(400) : DSCHED_FOREVER) == 0) {
                sim_work(rnd(60));
                if (i + 1u < NMTX && rnd(2) != 0u && dsched_mutex_lock(&mtx[i + 1u], rnd(300)) == 0) {
                    sim_work(rnd(40));
                    dsched_mutex_unlock(&mtx[i + 1u]);
                }
                if (rnd(3) == 0u) {
                    dsched_sleep_us(rnd(80));
                }
                dsched_mutex_unlock(&mtx[i]);
            }
            break;
        }
        case 3:
            dsched_sem_give(&sem[rnd(NSEM)], NULL);
            break;
        case 4:
            dsched_sem_take(&sem[rnd(NSEM)], rnd(300));
            break;
        case 5:
            dsched_evgrp_set(&evg, 1u << rnd(4), NULL);
            break;
        case 6:
            dsched_evgrp_wait(&evg, 1u + rnd(15), rnd(2) != 0u, rnd(2) != 0u, rnd(300), NULL);
            break;
        case 7:
            sim_work(rnd(300));
            break;
        case 8:
            if (rnd(2) != 0u) {
                dsched_yield();
            } else {
                dsched_sleep_us(rnd(100));
            }
            break;
        case 9:
            dsched_timer_start(&tmr, rnd(200), rnd(2) != 0u ? 50u + rnd(200) : 0u);
            break;
        default:
            dsched_timer_stop(&tmr);
            break;
        }
    }
    for (;;) {
        dsched_sleep_us(1000);
    }
}

static dsched_task_t *make_task(unsigned i)
{
    dsched_task_cfg_t g;
    memset(&g, 0, sizeof g);
    g.name = "t";
    g.entry = body;
    g.arg = (void *)(uintptr_t)i;
    unsigned q = rnd(4);
    if (q == 0u) {
        g.level = 1;
        g.policy = DSCHED_ORDINARY;
        g.nice = (int8_t)((int)rnd(10) - 5);
    } else if (q == 1u && hard_on) {
        g.level = (uint8_t)(64u + rnd(8));
        g.policy = rnd(2) != 0u ? DSCHED_RR : DSCHED_FIFO;
        g.period_us = 2000u + rnd(3000);
        g.budget_us = 100u + rnd(700);
    } else {
        g.level = (uint8_t)(3u + rnd(8));
        g.policy = rnd(2) != 0u ? DSCHED_RR : DSCHED_FIFO;
    }
    g.core = (int)rnd(NC + 1u) - 1;
    return sim_spawn_cfg(&g);
}

/* Stops, resumes and deletes at random. A task that holds nothing is deleted and replaced; one that holds a
 * mutex is only stopped (a deleted owner leaves its mutex held for good, C2). */
static void controller(void *a)
{
    (void)a;
    for (unsigned k = 0; k < 200u; k++) {
        dsched_sleep_us(rnd(300));
        unsigned i = rnd(NTASK);
        dsched_task_t *t = tk[i];
        dsched_task_suspend(t);
        if (t->on_core != 0u) {
            bad = "suspend returned while the task runs";
        }
        if (rnd(2) != 0u) {
            sim_work(rnd(100));
        }
        if (rnd(4) == 0u && t->held == NULL && deleted < 3u) {
            if (dsched_task_delete(t) == 0) {
                sim_poison(t);
                deleted++;
                tk[i] = make_task(i);
            }
        } else {
            dsched_task_resume(t);
        }
    }
}

static int run_seed(uint32_t s)
{
    sim_cfg_t k;
    memset(&k, 0, sizeof k);
    k.chooser = choose;
    k.kernel_cost_us = s % 3u == 2u ? 4u : s & 1u;
    cs = s * 7919u;
    rs = s * 104729u;
    bad = NULL;
    deleted = 0;
    hard_on = (s & 2u) != 0u;
    memset(tk, 0, sizeof tk);
    sim_reset(&k);
    dsched_service_start(&svc, svc_stack, sizeof svc_stack, "timer");
    for (unsigned i = 0; i < NMTX; i++) {
        dsched_mutex_init(&mtx[i], false);
    }
    for (unsigned i = 0; i < NSEM; i++) {
        dsched_sem_init(&sem[i], 3, 0);
    }
    dsched_evgrp_init(&evg);
    dsched_timer_init(&tmr, tmr_cb, NULL);
    for (unsigned i = 0; i < NTASK; i++) {
        tk[i] = make_task(i);
    }
    sim_spawn("ctl", controller, NULL, 130, DSCHED_FIFO, 0);
    sim_stop_t st = sim_run_until(40000);
    const char *why = bad != NULL ? bad : sim_violation() != NULL ? sim_violation() : st != SIM_STOP_TIME ? "stopped early" : NULL;
    if (why != NULL) {
        printf("%u cores seed %u: %s at %llu\n", (unsigned)NC, (unsigned)s, why, (unsigned long long)sim_now());
        return 1;
    }
    return 0;
}

/* Seeds that found a fault once, run on every pass whatever range was asked for. */
static const uint32_t kept_seeds[] = { 2346u, 3386u, 3915u };

int main(int argc, char **argv)
{
    uint32_t n = argc > 1 ? (uint32_t)atoi(argv[1]) : 5u;
    uint32_t first = argc > 2 ? (uint32_t)atoi(argv[2]) : 1u;
    unsigned fails = 0;
    for (uint32_t s = first; s < first + n; s++) {
        fails += (unsigned)run_seed(s);
    }
    for (unsigned i = 0; i < sizeof kept_seeds / sizeof kept_seeds[0]; i++) {
        fails += (unsigned)run_seed(kept_seeds[i]);
    }
    printf("%u cores: %u seeds from %u\n", (unsigned)NC, (unsigned)n, (unsigned)first);
    CHECK_INT(fails, 0);
    return t_report("test_dsched_fuzz");
}
