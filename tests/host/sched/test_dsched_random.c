/* Wider random schedules against the scheduler core: queues with item accounting, semaphores with token accounting, recursive
 * mutexes, interrupts on every core, two controllers that stop, resume and delete, free resumes, tasks that exit themselves,
 * restricted allowed sets (seeds with bit 16), and a final check that every task finished. Written by the third review (fuzz7); the same
 * seed gives the same run.
 *
 *   test_dsched_random_N [seeds [first]]    default 5 seeds from 1; prints the seed of every failing run
 *
 * `make sched-random SEEDS=5000` runs a long pass. */
#include <stdio.h>
#include <stdlib.h>

#include "sched_test.h"
#define NT 7u
#define NM 3u
static dsched_mutex_t mx[NM];
static int in_mx[NM];
static dsched_sem_t se[2];
static dsched_queue_t q;
static uint32_t qb[3];
static dsched_evgrp_t ev;
static dsched_timer_t tm, tm2;
static dsched_task_t *tk[NT];
static dsched_task_t svc;
static uint8_t svcs[SIM_STACK_BYTES] __attribute__((aligned(16)));
static const char *bad;
static char bb[160];
static uint32_t R, CR;
static bool hard_on, sub_on;
static unsigned done_[NT], stopped[NT], alive[NT];
static int s_given[2], s_taken[2];
static uint32_t q_seq;
static uint8_t q_got[65536];
static unsigned q_sent, q_recv;
static unsigned K = 60;
static unsigned dels, dirty;
static bool freeall;
#define BAD(...)                                                                                                                 \
    do {                                                                                                                         \
        if (!bad) {                                                                                                              \
            snprintf(bb, sizeof bb, __VA_ARGS__);                                                                                \
            bad = bb;                                                                                                            \
        }                                                                                                                        \
    } while (0)
static unsigned rnd(unsigned n)
{
    R = R * 1103515245u + 12345u;
    return ((R >> 16) & 0x7fffu) % n;
}
static const char *chk(void)
{
    for (unsigned i = 0; i < NT; i++) {
        dsched_task_t *t = tk[i];
        if (!t || t->state == DSCHED_ST_FREE || t->state > DSCHED_ST_ZOMBIE)
            continue;
        uint8_t w = 0;
        for (dsched_mutex_t *m = t->held; m; m = m->next_held) {
            dsched_task_t *f = dsched_waitq_first(&m->wq);
            if (m->owner != t)
                return "lists a mutex it does not own";
            if (f && f->level > w)
                w = f->level;
        }
        if (w != t->inh)
            return "inh";
        if (t->on_core && t->on_core <= NC && !(t->allowed & (1u << (t->on_core - 1))))
            return "outside allowed";
        if (t->wait && !(t->wait_kind & DSCHED_WK_HANDED)) {
            uint8_t l = 255;
            bool in = false;
            for (dsched_node_t *n = t->wait->head.next; n != &t->wait->head; n = n->next) {
                dsched_task_t *z = DSCHED_TASK_OF_LINK(n);
                if (z->level > l)
                    return "waitlist order";
                l = z->level;
                in |= z == t;
            }
            if (!in)
                return "not in wait list";
        }
        if (t->state == DSCHED_ST_SUSPENDED && (dsched_node_linked(&t->link) || t->wait || t->tq.state))
            return "suspended task somewhere";
    }
    for (int i = 0; i < 2; i++)
        if (se[i].count && !dsched_waitq_empty(&se[i].wq))
            return "token and waiter";
    for (unsigned i = 0; i < NM; i++)
        if (!mx[i].depth && (!dsched_waitq_empty(&mx[i].wq) || mx[i].owner))
            return "free mutex waiter/owner";
    if (q.count > q.length)
        return "q count";
    return NULL;
}
static int ch(unsigned n, const sim_action_t *a, void *u)
{
    (void)a;
    (void)u;
    if (!sim_lock_held() && !bad) {
        const char *r = chk();
        if (r)
            BAD("%s", r);
    }
    CR = CR * 1103515245u + 12345u;
    return n == 1 ? 0 : (int)(((CR >> 16) & 0x7fff) % n);
}
static void cb(void *a)
{
    (void)a;
    if (dsched_sem_give(&se[0], NULL) == 0)
        s_given[0]++;
}
static void cb2(void *a)
{
    (void)a;
    sim_work(3);
    dsched_timer_start(&tm2, 50 + rnd(100), 0);
}
static void isr(void *a)
{
    (void)a;
    switch (rnd(4)) {
    case 0: {
        unsigned i = rnd(2);
        if (dsched_sem_give(&se[i], NULL) == 0)
            s_given[i]++;
        break;
    }
    case 1: {
        uint32_t v = q_seq++;
        if (dsched_queue_send(&q, &v, rnd(2), 0, NULL) == 0)
            q_sent++;
        break;
    }
    case 2:
        dsched_evgrp_set(&ev, 1u << rnd(4), NULL);
        break;
    default: {
        unsigned i = rnd(2);
        if (dsched_sem_take(&se[i], 0) == 0)
            s_taken[i]++;
    }
    }
}
static void lockit(unsigned i)
{
    if (in_mx[i]++)
        BAD("mutual exclusion");
}
static void unlockit(unsigned i)
{
    in_mx[i]--;
    int r = dsched_mutex_unlock(&mx[i]);
    if (r)
        BAD("unlock %d", r);
}
static void to_chk(uint64_t t0, uint64_t to, int r)
{
    if (r == -DSCHED_ETIMEDOUT && sim_now() < t0 + to)
        BAD("early timeout");
}
static void body(void *a)
{
    unsigned me = (unsigned)(uintptr_t)a;
    for (unsigned k = 0; k < K; k++) {
        uint64_t t0 = sim_now(), to;
        int r;
        switch (rnd(13)) {
        case 0:
        case 1:
        case 2: {
            unsigned i = rnd(NM);
            to = rnd(2) ? rnd(400) : DSCHED_FOREVER;
            r = dsched_mutex_lock(&mx[i], to);
            if (!r) {
                lockit(i);
                sim_work(rnd(60));
                if (i == 2) {
                    if (rnd(2) && dsched_mutex_lock(&mx[2], 0) == 0) {
                        sim_work(rnd(10));
                        dsched_mutex_unlock(&mx[2]);
                    }
                } else if (rnd(2) && !dsched_mutex_lock(&mx[i + 1], rnd(300))) {
                    lockit(i + 1);
                    sim_work(rnd(40));
                    if (i == 0 && rnd(2) && !dsched_mutex_lock(&mx[2], rnd(300))) {
                        lockit(2);
                        sim_work(rnd(20));
                        unlockit(2);
                    }
                    unlockit(i + 1);
                }
                if (!rnd(3))
                    dsched_sleep_us(rnd(80));
                unlockit(i);
            } else if (to != DSCHED_FOREVER && to)
                to_chk(t0, to, r);
            else if (to)
                BAD("lock forever %d", r);
            break;
        }
        case 3: {
            unsigned i = rnd(2);
            if (!dsched_sem_give(&se[i], NULL))
                s_given[i]++;
            break;
        }
        case 4: {
            unsigned i = rnd(2);
            to = rnd(300);
            r = dsched_sem_take(&se[i], to);
            if (!r)
                s_taken[i]++;
            else
                to_chk(t0, to, r);
            break;
        }
        case 5:
            dsched_evgrp_set(&ev, 1u << rnd(4), NULL);
            break;
        case 6:
            to = rnd(300);
            r = dsched_evgrp_wait(&ev, 1 + rnd(15), rnd(2), rnd(2), to, NULL);
            to_chk(t0, to, r);
            break;
        case 7:
            sim_work(rnd(300));
            break;
        case 8:
            if (rnd(2))
                dsched_yield();
            else {
                to = rnd(100);
                dsched_sleep_us(to);
                if (sim_now() < t0 + to)
                    BAD("early sleep");
            }
            break;
        case 9:
            dsched_timer_start(&tm, rnd(200), rnd(2) ? 50 + rnd(200) : 0);
            break;
        case 10:
            dsched_timer_stop(&tm);
            break;
        case 11: {
            uint32_t v = q_seq++;
            to = rnd(300);
            r = dsched_queue_send(&q, &v, rnd(3) == 0, to, NULL);
            if (!r)
                q_sent++;
            else
                to_chk(t0, to, r);
            break;
        }
        default: {
            uint32_t v = 0;
            to = rnd(300);
            r = dsched_queue_receive(&q, &v, to);
            if (!r) {
                q_recv++;
                if (v >= q_seq || q_got[v & 65535]++)
                    BAD("item twice");
            } else
                to_chk(t0, to, r);
        }
        }
    }
    done_[me] = 1;
    if (!freeall && (me == NT - 1 || rnd(3) == 0)) {
        alive[me] = 0;
        dsched_task_exit();
    }
    for (;;)
        dsched_sleep_us(1000);
}
static dsched_task_t *mk(unsigned i)
{
    dsched_task_cfg_t g;
    memset(&g, 0, sizeof g);
    g.name = "t";
    g.entry = body;
    g.arg = (void *)(uintptr_t)i;
    unsigned z = rnd(4);
    if (!z) {
        g.level = 1;
        g.policy = DSCHED_ORDINARY;
        g.nice = (int8_t)((int)rnd(40) - 20);
    } else if (z == 1 && hard_on) {
        g.level = (uint8_t)(64 + rnd(4));
        g.policy = rnd(2) ? DSCHED_RR : DSCHED_FIFO;
        g.period_us = 1000 + rnd(3000);
        g.budget_us = 50 + rnd(300);
    } else {
        g.level = (uint8_t)(3 + rnd(4));
        g.policy = rnd(2) ? DSCHED_RR : DSCHED_FIFO;
    }
    g.core = (int)rnd(NC + 1) - 1;
    if (sub_on && g.core >= 0 && rnd(2))
        g.allowed = (uint8_t)((1u << g.core) | (1u << rnd(NC)));
    alive[i] = 1;
    done_[i] = 0;
    return sim_spawn_cfg(&g);
}
static dsched_mutex_t cl;
static void wild(void *a)
{
    (void)a;
    for (unsigned k = 0; k < 120; k++) {
        unsigned i = rnd(NT);
        if (alive[i] && !done_[i]) {
            if (rnd(2))
                dsched_task_resume(tk[i]);
            else if (rnd(3) == 0) {
                dsched_task_suspend(tk[i]);
                dsched_task_resume(tk[i]);
            }
        }
        dsched_sleep_us(rnd(150));
    }
    for (unsigned k = 0; k < NT; k++)
        dsched_task_resume(tk[k]);
}
static void fin(void *a)
{
    (void)a;
    for (;;) {
        dsched_sleep_us(20000);
        for (unsigned i = 0; i < NT; i++)
            if (alive[i])
                dsched_task_resume(tk[i]);
    }
}
static void ctl(void *a)
{
    (void)a;
    for (unsigned k = 0; k < 80; k++) {
        dsched_sleep_us(rnd(300));
        unsigned i = rnd(NT);
        dsched_mutex_lock(&cl, DSCHED_FOREVER);
        dsched_task_t *t = tk[i];
        if (!t || !alive[i] || done_[i]) {
            dsched_mutex_unlock(&cl);
            continue;
        }
        int r = dsched_task_suspend(t);
        if (r == 0) {
            if (!freeall && t->on_core && t->state != DSCHED_ST_ZOMBIE && alive[i])
                BAD("suspend returned while on core");
            stopped[i] = 1;
            if (rnd(2))
                sim_work(rnd(100));
            else if (rnd(2))
                dsched_sleep_us(rnd(100));
            if (!freeall && alive[i] && !done_[i] && !rnd(4) && !t->held && dels < 3) {
                if (!dsched_task_delete(t)) {
                    dels++;
                    dirty = 1;
                    sim_poison(t);
                    tk[i] = mk(i);
                }
            } else
                dsched_task_resume(t);
        }
        stopped[i] = 0;
        dsched_mutex_unlock(&cl);
    }
}
static int seed(uint32_t s)
{
    sim_cfg_t k;
    memset(&k, 0, sizeof k);
    k.chooser = ch;
    k.kernel_cost_us = (s % 3) == 0 ? 0 : (s % 3) == 1 ? 1 : 4;
    CR = s * 7919u;
    R = s * 104729u;
    bad = NULL;
    dels = dirty = 0;
    hard_on = s & 4;
    freeall = (s & 8) != 0;
    sub_on = (s & 16) != 0 && NC > 1;
    memset(tk, 0, sizeof tk);
    memset(in_mx, 0, sizeof in_mx);
    memset(q_got, 0, sizeof q_got);
    q_seq = q_sent = q_recv = 0;
    s_given[0] = s_given[1] = s_taken[0] = s_taken[1] = 0;
    sim_reset(&k);
    dsched_service_start(&svc, svcs, sizeof svcs, "timer");
    for (unsigned i = 0; i < NM; i++)
        dsched_mutex_init(&mx[i], i == 2);
    dsched_mutex_init(&cl, false);
    for (int i = 0; i < 2; i++)
        dsched_sem_init(&se[i], 3, 0);
    dsched_queue_init(&q, qb, 4, 3);
    dsched_evgrp_init(&ev);
    dsched_timer_init(&tm, cb, NULL);
    dsched_timer_init(&tm2, cb2, NULL);
    dsched_timer_start(&tm2, 100, 0);
    for (unsigned i = 0; i < NT; i++)
        tk[i] = mk(i);
    sim_spawn("c0", ctl, 0, 130, DSCHED_FIFO, 0);
    if (NC > 1)
        sim_spawn("c1", ctl, 0, 129, DSCHED_FIFO, NC - 1);
    if (freeall) {
        sim_spawn("w", wild, 0, 131, DSCHED_FIFO, NC - 1);
        sim_spawn("fin", fin, 0, 132, DSCHED_FIFO, 0);
    }
    for (int i = 0; i < 120; i++)
        sim_at(rnd(30000), rnd(NC), isr, NULL);
    sim_stop_t st = SIM_STOP_TIME;
    for (uint64_t L = 40000; L <= 400000; L += 40000) {
        st = sim_run_until(L);
        bool all = true;
        for (unsigned i = 0; i < NT; i++)
            all = all && done_[i];
        if (st != SIM_STOP_TIME || all || bad)
            break;
    }
    const char *w = bad ? bad : sim_violation() ? sim_violation() : st != SIM_STOP_TIME ? "stopped early" : NULL;
    if (!w)
        for (unsigned i = 0; i < NT; i++)
            if (!done_[i]) {
                snprintf(bb, sizeof bb, "task %u never finished (state %d level %d)", i, tk[i]->state, tk[i]->level);
                w = bb;
            }
    if (!w && !dirty) {
        for (int i = 0; i < 2; i++)
            if (s_given[i] != s_taken[i] + (int)se[i].count) {
                snprintf(bb, sizeof bb, "tokens: given %d taken %d left %u", s_given[i], s_taken[i], se[i].count);
                w = bb;
            }
        if (q_sent != q_recv + q.count) {
            snprintf(bb, sizeof bb, "items: %u %u %u", q_sent, q_recv, q.count);
            w = bb;
        }
    }
    if (w) {
        printf("%d cores seed %u: %s at %llu\n", NC, s, w, (unsigned long long)sim_now());
        fflush(stdout);
        return 1;
    }
    return 0;
}
int main(int c, char **v)
{
    uint32_t n = c > 1 ? (uint32_t)atoi(v[1]) : 5, f = c > 2 ? (uint32_t)atoi(v[2]) : 1;
    unsigned fails = 0;
    for (uint32_t s = f; s < f + n; s++)
        fails += (unsigned)seed(s);
    printf("%d cores: %u failing of %u from %u\n", NC, fails, n, f);
    CHECK(fails == 0);
    return t_report("test_dsched_random");
}
