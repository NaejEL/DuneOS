/* AC6 (SPEC-SCHED-01): semaphores, queues and event groups: C11 and C12 semantics, waiters served by
 * level then arrival, task and interrupt forms, a waiter that is stopped while it waits. */
#include "sched_s2.h"

/* --- Semaphore, one task ------------------------------------------------------------------- */

static dsched_sem_t sem_a, sem_b;

static void sem_basics_main(void *a)
{
    (void)a;
    dsched_sem_init(&sem_a, 1, 0);
    CHECK_INT(dsched_sem_take(&sem_a, 0), -DSCHED_ETIMEDOUT);
    CHECK_INT(dsched_sem_give(&sem_a, NULL), 0);
    CHECK_INT(dsched_sem_give(&sem_a, NULL), -DSCHED_EOVERFLOW);
    CHECK_INT(sem_a.count, 1);
    CHECK_INT(dsched_sem_take(&sem_a, 0), 0);
    CHECK_INT(dsched_sem_take(&sem_a, 0), -DSCHED_ETIMEDOUT);

    uint64_t t0 = sim_now();
    CHECK_INT(dsched_sem_take(&sem_a, 500), -DSCHED_ETIMEDOUT);
    CHECK_INT(sim_now() - t0, 500);

    dsched_sem_init(&sem_b, 3, 5);
    CHECK_INT(sem_b.count, 3);
    CHECK_INT(dsched_sem_give(&sem_b, NULL), -DSCHED_EOVERFLOW);
    for (int i = 0; i < 3; i++) {
        CHECK_INT(dsched_sem_take(&sem_b, 0), 0);
    }
    CHECK_INT(dsched_sem_take(&sem_b, 0), -DSCHED_ETIMEDOUT);
    bool hi = true;
    CHECK_INT(dsched_sem_give(&sem_b, &hi), 0);
    CHECK(!hi);
    dsched_sem_deinit(&sem_a);
}

static void test_semaphore_counts_saturates_and_times_out(void)
{
    s2_begin(1);
    s2_spawn("t", sem_basics_main, NULL, 10, 0);
    sim_finish(5000);
}

/* --- Waiters are served by level, then by arrival ------------------------------------------- */

static struct {
    dsched_sem_t sem;
    seq_t s;
    uint64_t got_at[5];
    int ids[5];
} W;

static const uint8_t wlevel[5] = { 10, 20, 10, 15, 12 };

static void order_waiter(void *a)
{
    int id = *(int *)a;
    CHECK_INT(dsched_sem_take(&W.sem, DSCHED_FOREVER), 0);
    W.got_at[id] = sim_now();
    seq_add(&W.s, id);
}

static void order_giver(void *a)
{
    (void)a;
    dsched_sleep_us(1000);
    for (int i = 0; i < 5; i++) {
        CHECK_INT(dsched_sem_give(&W.sem, NULL), 0);
        sim_work(100);
    }
}

static void test_waiters_are_served_by_level_then_arrival(void)
{
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        memset(&W, 0, sizeof W);
        s2_begin(seed);
        dsched_sem_init(&W.sem, 5, 0);
        for (int i = 0; i < 5; i++) {
            W.ids[i] = i;
            s2_spawn("w", order_waiter, &W.ids[i], wlevel[i], 0);
        }
        s2_spawn("g", order_giver, NULL, 5, LAST_CORE);
        sim_finish(10000);
        static const int want[5] = { 1, 3, 4, 0, 2 };
        CHECK_INT(W.s.n, 5);
        for (unsigned i = 0; i < W.s.n && i < 5; i++) {
            CHECK_INT(W.s.v[i], want[i]);
        }
        CHECK_INT(W.sem.count, 0);
        CHECK(dsched_waitq_empty(&W.sem.wq));
    }
}

/* --- A give and a timeout at the same instant: exactly one of them is served -------------------- */

static struct {
    dsched_sem_t sem;
    int r;
    uint64_t at;
    int64_t giver_offset;
} R;

static void race_waiter(void *a)
{
    (void)a;
    R.r = dsched_sem_take(&R.sem, 1000);
    R.at = sim_now();
}

static void race_giver(void *a)
{
    (void)a;
    dsched_sleep_until_us((uint64_t)(1000 + R.giver_offset));
    CHECK_INT(dsched_sem_give(&R.sem, NULL), 0);
}

static void test_a_give_and_a_timeout_never_both_serve_the_waiter(void)
{
    for (int64_t off = -1; off <= 1; off++) {
        for (uint32_t seed = 1; seed <= SEEDS; seed++) {
            memset(&R, 0, sizeof R);
            R.giver_offset = off;
            s2_begin(seed);
            dsched_sem_init(&R.sem, 1, 0);
            s2_spawn("w", race_waiter, NULL, 10, 0);
            s2_spawn("g", race_giver, NULL, 10, LAST_CORE);
            sim_finish(3000);
            int served = R.r == 0 ? 1 : 0;
            CHECK_INT(served + (int)R.sem.count, 1);
            if (off < 0) {
                CHECK_INT(R.r, 0);
                CHECK_INT(R.at, 999);
            } else if (off > 0) {
                CHECK_INT(R.r, -DSCHED_ETIMEDOUT);
                CHECK_INT(R.at, 1000);
            } else {
                CHECK(R.r == 0 || R.r == -DSCHED_ETIMEDOUT);
                CHECK_INT(R.at, 1000);
            }
            CHECK(dsched_waitq_empty(&R.sem.wq));
        }
    }
}

/* --- The interrupt form ---------------------------------------------------------------------- */

static struct {
    dsched_sem_t sem;
    uint64_t waiter_at;
    uint64_t low_done_at;
    bool hi;
    bool in_irq;
    int r;
} I;

static void irq_give(void *a)
{
    (void)a;
    I.in_irq = dsched_port_in_irq();
    CHECK_INT(dsched_sem_give(&I.sem, &I.hi), 0);
}

static void irq_waiter(void *a)
{
    (void)a;
    I.r = dsched_sem_take(&I.sem, DSCHED_FOREVER);
    I.waiter_at = sim_now();
}

static void irq_low(void *a)
{
    (void)a;
    sim_work(10000);
    I.low_done_at = sim_now();
}

static void test_an_interrupt_give_wakes_a_higher_task_at_once(void)
{
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        memset(&I, 0, sizeof I);
        s2_begin(seed);
        dsched_sem_init(&I.sem, 1, 0);
        s2_spawn("w", irq_waiter, NULL, 20, 0);
        s2_spawn("l", irq_low, NULL, 10, 0);
        sim_at(2000, 0, irq_give, NULL);
        sim_finish(20000);
        CHECK(I.in_irq);
        CHECK(I.hi);
        CHECK_INT(I.r, 0);
        CHECK_INT(I.waiter_at, 2000);
        CHECK_INT(I.low_done_at, 10000);
    }
}

static void test_an_interrupt_give_for_a_lower_task_does_not_preempt(void)
{
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        memset(&I, 0, sizeof I);
        s2_begin(seed);
        dsched_sem_init(&I.sem, 1, 0);
        s2_spawn("w", irq_waiter, NULL, 5, 0);
        s2_spawn("l", irq_low, NULL, 10, 0);
        sim_at(2000, 0, irq_give, NULL);
        sim_finish(20000);
        CHECK(!I.hi);
        CHECK_INT(I.low_done_at, 10000);
        CHECK_INT(I.waiter_at, 10000);
    }
}

/* --- A waiter that is stopped does not take the count; resumed, it asks again ------------------ */

static struct {
    dsched_sem_t sem;
    dsched_task_t *waiter;
    int r;
    uint64_t at;
    uint64_t resume_at;
    uint64_t timeout_us;
    int stage;
} S;

static void stop_waiter(void *a)
{
    (void)a;
    S.r = dsched_sem_take(&S.sem, S.timeout_us);
    S.at = sim_now();
    S.stage = 2;
}

static void stop_controller(void *a)
{
    (void)a;
    dsched_sleep_us(1000);
    CHECK_INT(dsched_task_suspend(S.waiter), 0);
    CHECK(dsched_waitq_empty(&S.sem.wq));
    CHECK_INT(dsched_sem_give(&S.sem, NULL), 0);
    CHECK_INT(S.sem.count, 1);
    dsched_sleep_until_us(S.resume_at);
    CHECK_INT(S.stage, 0);
    dsched_task_resume(S.waiter);
}

static void test_a_stopped_waiter_does_not_take_the_count_and_keeps_its_deadline(void)
{
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        memset(&S, 0, sizeof S);
        S.timeout_us = DSCHED_FOREVER;
        S.resume_at = 3000;
        s2_begin(seed);
        dsched_sem_init(&S.sem, 1, 0);
        S.waiter = s2_spawn("w", stop_waiter, NULL, 10, 0);
        s2_spawn("c", stop_controller, NULL, 20, LAST_CORE);
        sim_finish(10000);
        CHECK_INT(S.r, 0);
        CHECK_INT(S.at, 3000);
        CHECK_INT(S.sem.count, 0);
    }
    /* the deadline is the one of the call, whatever the stop did to the wait */
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        memset(&S, 0, sizeof S);
        S.timeout_us = 5000;
        S.resume_at = 4000;
        s2_begin(seed);
        dsched_sem_init(&S.sem, 1, 0);
        S.waiter = s2_spawn("w", stop_waiter, NULL, 10, 0);
        s2_spawn("c", stop_controller, NULL, 20, LAST_CORE);
        sim_finish(10000);
        CHECK_INT(S.r, 0);
        CHECK_INT(S.at, 4000);
    }
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        memset(&S, 0, sizeof S);
        S.timeout_us = 2000;
        S.resume_at = 4000;
        s2_begin(seed);
        dsched_sem_init(&S.sem, 1, 0);
        S.waiter = s2_spawn("w", stop_waiter, NULL, 10, 0);
        s2_spawn("c", stop_controller, NULL, 20, LAST_CORE);
        sim_finish(10000);
        /* the count was there when it ran again, so it takes it even past its deadline */
        CHECK_INT(S.r, 0);
        CHECK_INT(S.at, 4000);
    }
}

static void delete_controller(void *a)
{
    (void)a;
    dsched_sleep_us(1000);
    CHECK_INT(dsched_task_delete(S.waiter), 0);
    sim_poison(S.waiter);
    CHECK(dsched_waitq_empty(&S.sem.wq));
    CHECK_INT(dsched_sem_give(&S.sem, NULL), 0);
    CHECK_INT(S.sem.count, 1);
}

static void test_a_deleted_waiter_leaves_the_list(void)
{
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        memset(&S, 0, sizeof S);
        S.timeout_us = DSCHED_FOREVER;
        s2_begin(seed);
        dsched_sem_init(&S.sem, 1, 0);
        S.waiter = s2_spawn("w", stop_waiter, NULL, 10, 0);
        s2_spawn("c", delete_controller, NULL, 20, LAST_CORE);
        sim_finish(10000);
        CHECK_INT(S.stage, 0);
        CHECK_INT(S.sem.count, 1);
    }
}

/* --- Queue ------------------------------------------------------------------------------------ */

typedef struct { int a; char b[4]; } item_t;

static void queue_basics_main(void *a)
{
    (void)a;
    item_t buf[3];
    dsched_queue_t q;
    item_t in, out;
    CHECK_INT(dsched_queue_init(&q, buf, sizeof(item_t), 0), -DSCHED_EINVAL);
    CHECK_INT(dsched_queue_init(&q, NULL, sizeof(item_t), 3), -DSCHED_EINVAL);
    CHECK_INT(dsched_queue_init(&q, buf, sizeof(item_t), 3), 0);

    uint64_t t0 = sim_now();
    CHECK_INT(dsched_queue_receive(&q, &out, 0), -DSCHED_ETIMEDOUT);
    CHECK_INT(dsched_queue_receive(&q, &out, 300), -DSCHED_ETIMEDOUT);
    CHECK_INT(sim_now() - t0, 300);

    for (int i = 1; i <= 3; i++) {
        in = (item_t){ i, { 'a', 'b', 'c', 0 } };
        CHECK_INT(dsched_queue_send(&q, &in, false, 0, NULL), 0);
        in.a = -1;
        memcpy(in.b, "zzz", 4);
    }
    CHECK_INT(dsched_queue_send(&q, &in, false, 0, NULL), -DSCHED_ETIMEDOUT);
    CHECK_INT(dsched_queue_send(&q, &in, true, 0, NULL), -DSCHED_ETIMEDOUT);
    t0 = sim_now();
    CHECK_INT(dsched_queue_send(&q, &in, false, 200, NULL), -DSCHED_ETIMEDOUT);
    CHECK_INT(sim_now() - t0, 200);
    for (int i = 1; i <= 3; i++) {
        CHECK_INT(dsched_queue_receive(&q, &out, 0), 0);
        CHECK_INT(out.a, i);
        CHECK_STR(out.b, "abc");
    }
    CHECK_INT(q.count, 0);

    int v;
    for (v = 10; v < 12; v++) {
        in.a = v;
        CHECK_INT(dsched_queue_send(&q, &in, false, 0, NULL), 0);
    }
    in.a = 12;
    CHECK_INT(dsched_queue_send(&q, &in, true, 0, NULL), 0);
    static const int want[3] = { 12, 10, 11 };
    for (int i = 0; i < 3; i++) {
        CHECK_INT(dsched_queue_receive(&q, &out, 0), 0);
        CHECK_INT(out.a, want[i]);
    }
    /* the ring wraps */
    for (int round = 0; round < 10; round++) {
        for (int i = 0; i < 2; i++) {
            in.a = round * 10 + i;
            CHECK_INT(dsched_queue_send(&q, &in, false, 0, NULL), 0);
        }
        for (int i = 0; i < 2; i++) {
            CHECK_INT(dsched_queue_receive(&q, &out, 0), 0);
            CHECK_INT(out.a, round * 10 + i);
        }
    }
    dsched_queue_deinit(&q);

    dsched_queue_t z;
    CHECK_INT(dsched_queue_init(&z, NULL, 0, 2), 0);
    CHECK_INT(dsched_queue_send(&z, NULL, false, 0, NULL), 0);
    CHECK_INT(dsched_queue_send(&z, NULL, false, 0, NULL), 0);
    CHECK_INT(dsched_queue_send(&z, NULL, false, 0, NULL), -DSCHED_ETIMEDOUT);
    CHECK_INT(dsched_queue_receive(&z, NULL, 0), 0);
    CHECK_INT(z.count, 1);
}

static void test_queue_is_fifo_copies_and_times_out(void)
{
    s2_begin(1);
    s2_spawn("t", queue_basics_main, NULL, 10, 0);
    sim_finish(5000);
}

static struct {
    dsched_queue_t q;
    int buf[2];
    uint64_t sent_at[6];
    int got[6];
    unsigned ngot;
} Q;

static void q_producer(void *a)
{
    (void)a;
    for (int i = 0; i < 6; i++) {
        CHECK_INT(dsched_queue_send(&Q.q, &i, false, DSCHED_FOREVER, NULL), 0);
        Q.sent_at[i] = sim_now();
    }
}

static void q_consumer(void *a)
{
    (void)a;
    for (int i = 0; i < 6; i++) {
        dsched_sleep_us(100);
        int v = -1;
        CHECK_INT(dsched_queue_receive(&Q.q, &v, DSCHED_FOREVER), 0);
        Q.got[Q.ngot++] = v;
    }
}

static void test_a_full_queue_blocks_the_sender_until_a_receive(void)
{
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        memset(&Q, 0, sizeof Q);
        s2_begin(seed);
        CHECK_INT(dsched_queue_init(&Q.q, Q.buf, sizeof(int), 2), 0);
        s2_spawn("p", q_producer, NULL, 10, 0);
        s2_spawn("c", q_consumer, NULL, 10, LAST_CORE);
        sim_finish(5000);
        CHECK_INT(Q.ngot, 6);
        for (int i = 0; i < 6; i++) {
            CHECK_INT(Q.got[i], i);
        }
        static const uint64_t want_at[6] = { 0, 0, 100, 200, 300, 400 };
        for (int i = 0; i < 6; i++) {
            CHECK_INT(Q.sent_at[i], want_at[i]);
        }
    }
}

#define NPROD 2
#define NITEM 15

static struct {
    dsched_queue_t q;
    int buf[4];
    int seen[NPROD * 1000];
    int last[2][NPROD];
    unsigned total;
    int ids[4];
} M;

static void m_producer(void *a)
{
    int id = *(int *)a;
    for (int i = 0; i < NITEM; i++) {
        int v = id * 1000 + i;
        CHECK_INT(dsched_queue_send(&M.q, &v, false, DSCHED_FOREVER, NULL), 0);
        if (i % 3 == 0) {
            sim_work(10);
        }
    }
}

static void m_consumer(void *a)
{
    int id = *(int *)a;
    for (;;) {
        int v;
        if (dsched_queue_receive(&M.q, &v, 5000) != 0) {
            return;
        }
        int p = v / 1000, i = v % 1000;
        M.seen[v]++;
        M.total++;
        CHECK(i > M.last[id][p]);
        M.last[id][p] = i;
        if (i % 4 == 0) {
            sim_work(15);
        }
    }
}

static void test_producers_and_consumers_on_several_cores_lose_nothing(void)
{
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        memset(&M, 0, sizeof M);
        for (int c = 0; c < 2; c++) {
            for (int p = 0; p < NPROD; p++) {
                M.last[c][p] = -1;
            }
        }
        s2_begin(seed);
        CHECK_INT(dsched_queue_init(&M.q, M.buf, sizeof(int), 4), 0);
        for (int i = 0; i < 4; i++) {
            M.ids[i] = i % 2;
        }
        s2_spawn("p0", m_producer, &M.ids[0], 10, 0);
        s2_spawn("p1", m_producer, &M.ids[1], 10, LAST_CORE);
        s2_spawn("c0", m_consumer, &M.ids[0], 10, 0);
        s2_spawn("c1", m_consumer, &M.ids[1], 10, LAST_CORE);
        sim_finish(100000);
        CHECK_INT(M.total, NPROD * NITEM);
        for (int p = 0; p < NPROD; p++) {
            for (int i = 0; i < NITEM; i++) {
                CHECK_INT(M.seen[p * 1000 + i], 1);
            }
        }
    }
}

static struct {
    dsched_queue_t q;
    int buf[2];
    int r[4];
    bool hi;
} QI;

static void q_irq_send(void *a)
{
    int v = (int)(intptr_t)a;
    QI.r[v - 1] = dsched_queue_send(&QI.q, &v, false, 0, v == 1 ? &QI.hi : NULL);
}

static void q_irq_receiver(void *a)
{
    (void)a;
    int v;
    CHECK_INT(dsched_queue_receive(&QI.q, &v, DSCHED_FOREVER), 0);
    CHECK_INT(v, 1);
    sim_work(5000);
}

static void test_the_interrupt_form_of_send_never_blocks(void)
{
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        memset(&QI, 0, sizeof QI);
        s2_begin(seed);
        CHECK_INT(dsched_queue_init(&QI.q, QI.buf, sizeof(int), 2), 0);
        s2_spawn("r", q_irq_receiver, NULL, 20, 0);
        sim_at(1000, 0, q_irq_send, (void *)(intptr_t)1);
        sim_at(1100, 0, q_irq_send, (void *)(intptr_t)2);
        sim_at(1200, 0, q_irq_send, (void *)(intptr_t)3);
        sim_at(1300, 0, q_irq_send, (void *)(intptr_t)4);
        sim_finish(10000);
        CHECK(QI.hi);
        CHECK_INT(QI.r[0], 0);
        CHECK_INT(QI.r[1], 0);
        CHECK_INT(QI.r[2], 0);
        CHECK_INT(QI.r[3], -DSCHED_ETIMEDOUT);
    }
}

static struct {
    dsched_queue_t q;
    int buf[2];
    dsched_task_t *receiver;
    int r, v;
    uint64_t at;
} QS;

static void qs_receiver(void *a)
{
    (void)a;
    QS.r = dsched_queue_receive(&QS.q, &QS.v, DSCHED_FOREVER);
    QS.at = sim_now();
}

static void qs_controller(void *a)
{
    (void)a;
    dsched_sleep_us(1000);
    CHECK_INT(dsched_task_suspend(QS.receiver), 0);
    int v = 77;
    CHECK_INT(dsched_queue_send(&QS.q, &v, false, 0, NULL), 0);
    dsched_sleep_us(1000);
    CHECK_INT(QS.at, 0);
    dsched_task_resume(QS.receiver);
}

static void test_a_stopped_receiver_finds_the_item_when_resumed(void)
{
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        memset(&QS, 0, sizeof QS);
        s2_begin(seed);
        CHECK_INT(dsched_queue_init(&QS.q, QS.buf, sizeof(int), 2), 0);
        QS.receiver = s2_spawn("r", qs_receiver, NULL, 10, 0);
        s2_spawn("c", qs_controller, NULL, 20, LAST_CORE);
        sim_finish(10000);
        CHECK_INT(QS.r, 0);
        CHECK_INT(QS.v, 77);
        CHECK_INT(QS.at, 2000);
    }
}

/* --- Event group ----------------------------------------------------------------------------- */

static dsched_evgrp_t eg;

static void evgrp_basics_main(void *a)
{
    (void)a;
    dsched_evgrp_init(&eg);
    uint32_t out = 99;
    CHECK_INT(dsched_evgrp_set(&eg, 0x1000000u, NULL), -DSCHED_EINVAL);
    CHECK_INT(dsched_evgrp_clear(&eg, 0x1000000u), -DSCHED_EINVAL);
    CHECK_INT(dsched_evgrp_wait(&eg, 0, false, false, 0, &out), -DSCHED_EINVAL);
    CHECK_INT(dsched_evgrp_wait(&eg, 0x1000000u, false, false, 0, &out), -DSCHED_EINVAL);
    CHECK_INT(dsched_evgrp_set(&eg, 0x5, NULL), 0);
    CHECK_INT(dsched_evgrp_set(&eg, 0x2, NULL), 0);
    CHECK_INT(dsched_evgrp_get(&eg), 7);
    CHECK_INT(dsched_evgrp_clear(&eg, 0x1), 0);
    CHECK_INT(dsched_evgrp_get(&eg), 6);

    CHECK_INT(dsched_evgrp_wait(&eg, 0x3, false, false, 0, &out), 0);
    CHECK_INT(out, 6);
    CHECK_INT(dsched_evgrp_wait(&eg, 0x3, true, false, 0, &out), 0);
    CHECK_INT(out, 6);
    CHECK_INT(dsched_evgrp_get(&eg), 4);
    CHECK_INT(dsched_evgrp_wait(&eg, 0x6, false, true, 0, &out), -DSCHED_ETIMEDOUT);
    CHECK_INT(out, 4);
    uint64_t t0 = sim_now();
    CHECK_INT(dsched_evgrp_wait(&eg, 0x6, true, true, 250, NULL), -DSCHED_ETIMEDOUT);
    CHECK_INT(sim_now() - t0, 250);
    CHECK_INT(dsched_evgrp_get(&eg), 4);
    CHECK_INT(dsched_evgrp_set(&eg, 0x2, NULL), 0);
    CHECK_INT(dsched_evgrp_wait(&eg, 0x6, true, true, 0, &out), 0);
    CHECK_INT(out, 6);
    CHECK_INT(dsched_evgrp_get(&eg), 0);
    dsched_evgrp_deinit(&eg);
}

static void test_event_group_bits_any_all_and_clear(void)
{
    s2_begin(1);
    s2_spawn("t", evgrp_basics_main, NULL, 10, 0);
    sim_finish(5000);
}

static struct {
    dsched_evgrp_t g;
    int r[3];
    uint32_t out[3];
    uint64_t at[3];
    bool hi;
} E;

static void eg_all_waiter(void *a)
{
    (void)a;
    E.r[0] = dsched_evgrp_wait(&E.g, 0x3, true, true, DSCHED_FOREVER, &E.out[0]);
    E.at[0] = sim_now();
}

static void eg_any_waiter(void *a)
{
    (void)a;
    E.r[1] = dsched_evgrp_wait(&E.g, 0x1, false, false, DSCHED_FOREVER, &E.out[1]);
    E.at[1] = sim_now();
}

static void eg_timeout_waiter(void *a)
{
    (void)a;
    E.r[2] = dsched_evgrp_wait(&E.g, 0x8, false, false, 500, &E.out[2]);
    E.at[2] = sim_now();
}

static void eg_setter(void *a)
{
    (void)a;
    dsched_sleep_us(1000);
    CHECK_INT(dsched_evgrp_set(&E.g, 0x1, &E.hi), 0);
    dsched_sleep_us(1000);
    CHECK_INT(dsched_evgrp_set(&E.g, 0x2, NULL), 0);
}

static void test_event_group_wakes_each_waiter_whose_condition_holds(void)
{
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        memset(&E, 0, sizeof E);
        s2_begin(seed);
        dsched_evgrp_init(&E.g);
        s2_spawn("all", eg_all_waiter, NULL, 20, 0);
        s2_spawn("any", eg_any_waiter, NULL, 10, LAST_CORE);
        s2_spawn("to", eg_timeout_waiter, NULL, 10, 0);
        s2_spawn("set", eg_setter, NULL, 5, LAST_CORE);
        sim_finish(10000);
        CHECK_INT(E.r[1], 0);
        CHECK_INT(E.at[1], 1000);
        CHECK_INT(E.out[1], 1);
        CHECK_INT(E.r[0], 0);
        CHECK_INT(E.at[0], 2000);
        CHECK_INT(E.out[0], 3);
        CHECK_INT(E.r[2], -DSCHED_ETIMEDOUT);
        CHECK_INT(E.at[2], 500);
        CHECK_INT(E.out[2], 0);
        CHECK_INT(dsched_evgrp_get(&E.g), 0);
        CHECK(dsched_waitq_empty(&E.g.wq));
    }
}

/* --- A reaped task's storage comes back from the service task ----------------------------------- */

static int dead_calls;
static bool dead_in_service;

static void on_dead(dsched_task_t *t)
{
    (void)t;
    dead_calls++;
    dead_in_service = dead_in_service || dsched_current() == &s2_svc;
}

static void ends_by_returning(void *a)
{
    (void)a;
    sim_work(10);
}

static void test_finished_tasks_are_handed_back_by_the_service(void)
{
    static const dsched_hooks_t h = { .task_dead = on_dead };
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        dead_calls = 0;
        dead_in_service = true;
        sim_begin(seed, &h);
        s2_service();
        for (int i = 0; i < 6; i++) {
            s2_spawn("e", ends_by_returning, NULL, 10, i % NC);
        }
        sim_finish(5000);
        CHECK_INT(dead_calls, 6);
        CHECK(dead_in_service);
    }
}

int main(void)
{
    test_semaphore_counts_saturates_and_times_out();
    test_waiters_are_served_by_level_then_arrival();
    test_a_give_and_a_timeout_never_both_serve_the_waiter();
    test_an_interrupt_give_wakes_a_higher_task_at_once();
    test_an_interrupt_give_for_a_lower_task_does_not_preempt();
    test_a_stopped_waiter_does_not_take_the_count_and_keeps_its_deadline();
    test_a_deleted_waiter_leaves_the_list();
    test_queue_is_fifo_copies_and_times_out();
    test_a_full_queue_blocks_the_sender_until_a_receive();
    test_producers_and_consumers_on_several_cores_lose_nothing();
    test_the_interrupt_form_of_send_never_blocks();
    test_a_stopped_receiver_finds_the_item_when_resumed();
    test_event_group_bits_any_all_and_clear();
    test_event_group_wakes_each_waiter_whose_condition_holds();
    test_finished_tasks_are_handed_back_by_the_service();
    return t_report("test_dsched_sync");
}
