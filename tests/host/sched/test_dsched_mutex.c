/* AC7 (SPEC-SCHED-01): mutexes and priority inheritance across cores and through chains. */
#include "sched_s2.h"

/* The levels of up to three tasks, read by a task of its own at given virtual times. */
#define MAXS 6
static struct {
    dsched_task_t *t[3];
    uint64_t at[MAXS];
    unsigned ns;
    uint8_t lvl[MAXS][3];
} MON;

static void monitor_main(void *a)
{
    (void)a;
    for (unsigned i = 0; i < MON.ns; i++) {
        dsched_sleep_until_us(MON.at[i]);
        for (unsigned j = 0; j < 3; j++) {
            MON.lvl[i][j] = MON.t[j] != NULL ? MON.t[j]->level : 0;
        }
    }
}

static void monitor_start(dsched_task_t *a, dsched_task_t *b, dsched_task_t *c, unsigned n, const uint64_t *at)
{
    MON.t[0] = a;
    MON.t[1] = b;
    MON.t[2] = c;
    MON.ns = n;
    for (unsigned i = 0; i < n; i++) {
        MON.at[i] = at[i];
    }
    s2_spawn("mon", monitor_main, NULL, 31, LAST_CORE);
}

/* --- Rules of the mutex --------------------------------------------------------------------- */

static dsched_mutex_t mx, mr;
static int mb_r[6];
static uint64_t mb_at;

static void basics_owner(void *a)
{
    (void)a;
    dsched_mutex_init(&mx, false);
    dsched_mutex_init(&mr, true);
    CHECK_INT(dsched_mutex_unlock(&mx), -DSCHED_EPERM);
    CHECK_INT(dsched_mutex_lock(&mx, DSCHED_FOREVER), 0);
    CHECK_INT(dsched_mutex_lock(&mx, DSCHED_FOREVER), -DSCHED_EDEADLK);
    CHECK(mx.owner == dsched_current());
    dsched_sleep_us(2000);
    CHECK_INT(dsched_mutex_unlock(&mx), 0);
    CHECK_INT(dsched_mutex_unlock(&mx), -DSCHED_EPERM);

    for (int i = 0; i < 3; i++) {
        CHECK_INT(dsched_mutex_lock(&mr, 0), 0);
    }
    CHECK_INT(mr.depth, 3);
    for (int i = 0; i < 3; i++) {
        CHECK_INT(dsched_mutex_unlock(&mr), 0);
    }
    CHECK_INT(dsched_mutex_unlock(&mr), -DSCHED_EPERM);
    CHECK(mr.owner == NULL && mr.depth == 0);
}

static void basics_other(void *a)
{
    (void)a;
    dsched_sleep_us(1000);
    mb_r[0] = dsched_mutex_lock(&mx, 0);
    mb_r[1] = dsched_mutex_unlock(&mx);
    uint64_t t0 = sim_now();
    mb_r[2] = dsched_mutex_lock(&mx, 500);
    mb_at = sim_now() - t0;
    mb_r[3] = dsched_mutex_lock(&mx, DSCHED_FOREVER);
    mb_r[4] = dsched_mutex_unlock(&mx);
}

static void test_mutex_rules_owner_busy_timeout_and_recursion(void)
{
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        memset(mb_r, 0, sizeof mb_r);
        s2_begin(seed);
        s2_spawn("o", basics_owner, NULL, 10, 0);
        s2_spawn("x", basics_other, NULL, 10, LAST_CORE);
        sim_finish(10000);
        CHECK_INT(mb_r[0], -DSCHED_EBUSY);
        CHECK_INT(mb_r[1], -DSCHED_EPERM);
        CHECK_INT(mb_r[2], -DSCHED_ETIMEDOUT);
        CHECK_INT(mb_at, 500);
        CHECK_INT(mb_r[3], 0);
        CHECK_INT(mb_r[4], 0);
    }
}

/* --- The owner takes the level of the highest waiter, on another core ---------------------------- */

static struct {
    dsched_mutex_t m;
    dsched_task_t *owner, *waiter;
    uint8_t after;
    uint64_t got_at;
} I1;

static void i1_owner(void *a)
{
    (void)a;
    CHECK_INT(dsched_mutex_lock(&I1.m, DSCHED_FOREVER), 0);
    sim_work(5000);
    CHECK_INT(dsched_mutex_unlock(&I1.m), 0);
    I1.after = dsched_current()->level;
    dsched_sleep_us(20000);
}

static void i1_waiter(void *a)
{
    (void)a;
    dsched_sleep_us(1000);
    CHECK_INT(dsched_mutex_lock(&I1.m, DSCHED_FOREVER), 0);
    I1.got_at = sim_now();
    CHECK(I1.m.owner == dsched_current());
    CHECK_INT(dsched_mutex_unlock(&I1.m), 0);
}

static void test_the_owner_takes_the_level_of_the_highest_waiter(void)
{
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        memset(&I1, 0, sizeof I1);
        memset(&MON, 0, sizeof MON);
        s2_begin(seed);
        dsched_mutex_init(&I1.m, false);
        I1.owner = s2_spawn("o", i1_owner, NULL, 10, 0);
        I1.waiter = s2_spawn("w", i1_waiter, NULL, 25, LAST_CORE);
        static const uint64_t at[3] = { 500, 2000, 5500 };
        monitor_start(I1.owner, I1.waiter, NULL, 3, at);
        sim_finish(10000);
        CHECK_INT(MON.lvl[0][0], 10);
        CHECK_INT(MON.lvl[1][0], 25);
        CHECK_INT(MON.lvl[2][0], 10);
        CHECK_INT(I1.after, 10);
        CHECK_INT(I1.got_at, 5000);
    }
}

/* --- Through a chain of three mutexes ----------------------------------------------------------- */

#define CH3 3

static struct {
    dsched_mutex_t m[CH3];
    dsched_task_t *t[CH3 + 1];
    int idx[CH3 + 1];
    uint8_t lv[2][CH3 + 1];
} C3;

static void c3_task(void *a)
{
    int i = *(int *)a;
    dsched_sleep_us(100u * (unsigned)i);
    if (i < CH3) {
        CHECK_INT(dsched_mutex_lock(&C3.m[i], DSCHED_FOREVER), 0);
    }
    if (i > 0) {
        CHECK_INT(dsched_mutex_lock(&C3.m[i - 1], DSCHED_FOREVER), 0);
        CHECK_INT(dsched_mutex_unlock(&C3.m[i - 1]), 0);
    } else {
        dsched_sleep_us(5000);
    }
    if (i < CH3) {
        CHECK_INT(dsched_mutex_unlock(&C3.m[i]), 0);
    }
    dsched_sleep_us(30000);
}

static void c3_sampler(void *a)
{
    (void)a;
    dsched_sleep_until_us(2000);
    for (int i = 0; i <= CH3; i++) {
        C3.lv[0][i] = C3.t[i]->level;
    }
    dsched_sleep_until_us(9000);
    for (int i = 0; i <= CH3; i++) {
        C3.lv[1][i] = C3.t[i]->level;
    }
}

static void test_inheritance_follows_a_chain_of_three_mutexes(void)
{
    static const uint8_t base[CH3 + 1] = { 5, 8, 11, 30 };
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        memset(&C3, 0, sizeof C3);
        s2_begin(seed);
        for (int i = 0; i < CH3; i++) {
            dsched_mutex_init(&C3.m[i], false);
        }
        for (int i = 0; i <= CH3; i++) {
            C3.idx[i] = i;
            C3.t[i] = s2_spawn("c", c3_task, &C3.idx[i], base[i], i % NC);
        }
        s2_spawn("s", c3_sampler, NULL, 31, LAST_CORE);
        sim_finish(20000);
        for (int i = 0; i < CH3; i++) {
            CHECK_INT(C3.lv[0][i], 30);
            CHECK_INT(C3.lv[1][i], base[i]);
        }
        CHECK_INT(C3.lv[0][CH3], 30);
        for (int i = 0; i < CH3; i++) {
            CHECK(C3.m[i].depth == 0);
        }
    }
}

/* --- Releasing one of two contended mutexes ----------------------------------------------------- */

static struct {
    dsched_mutex_t a, b;
    dsched_task_t *o, *wa, *wb;
} T2;

static void t2_owner(void *x)
{
    (void)x;
    CHECK_INT(dsched_mutex_lock(&T2.a, DSCHED_FOREVER), 0);
    CHECK_INT(dsched_mutex_lock(&T2.b, DSCHED_FOREVER), 0);
    sim_work(3000);
    CHECK_INT(dsched_mutex_unlock(&T2.b), 0);
    sim_work(1000);
    CHECK_INT(dsched_mutex_unlock(&T2.a), 0);
    dsched_sleep_us(30000);
}

static void t2_wa(void *x)
{
    (void)x;
    dsched_sleep_us(500);
    CHECK_INT(dsched_mutex_lock(&T2.a, DSCHED_FOREVER), 0);
    CHECK_INT(dsched_mutex_unlock(&T2.a), 0);
}

static void t2_wb(void *x)
{
    (void)x;
    dsched_sleep_us(1000);
    CHECK_INT(dsched_mutex_lock(&T2.b, DSCHED_FOREVER), 0);
    CHECK_INT(dsched_mutex_unlock(&T2.b), 0);
}

static void test_the_owner_keeps_the_right_level_when_it_releases_one_of_two(void)
{
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        memset(&T2, 0, sizeof T2);
        memset(&MON, 0, sizeof MON);
        s2_begin(seed);
        dsched_mutex_init(&T2.a, false);
        dsched_mutex_init(&T2.b, false);
        T2.o = s2_spawn("o", t2_owner, NULL, 10, 0);
        T2.wa = s2_spawn("wa", t2_wa, NULL, 15, LAST_CORE);
        T2.wb = s2_spawn("wb", t2_wb, NULL, 25, LAST_CORE);
        static const uint64_t at[4] = { 700, 2000, 3500, 4500 };
        monitor_start(T2.o, NULL, NULL, 4, at);
        sim_finish(10000);
        CHECK_INT(MON.lvl[0][0], 15);
        CHECK_INT(MON.lvl[1][0], 25);
        CHECK_INT(MON.lvl[2][0], 15);
        CHECK_INT(MON.lvl[3][0], 10);
    }
}

/* --- The owner drops when a waiter times out, is stopped or is deleted -------------------------- */

typedef enum { LEAVE_TIMEOUT, LEAVE_SUSPEND, LEAVE_DELETE } leave_t;

static struct {
    dsched_mutex_t m;
    dsched_task_t *o, *w;
    leave_t how;
    int wr;
    uint64_t w_at;
    bool deleted;
} L;

static void l_owner(void *a)
{
    (void)a;
    CHECK_INT(dsched_mutex_lock(&L.m, DSCHED_FOREVER), 0);
    dsched_sleep_us(8000);
    CHECK_INT(dsched_mutex_unlock(&L.m), 0);
    dsched_sleep_us(30000);
}

static void l_waiter(void *a)
{
    (void)a;
    dsched_sleep_us(500);
    L.wr = dsched_mutex_lock(&L.m, L.how == LEAVE_TIMEOUT ? 2000 : DSCHED_FOREVER);
    L.w_at = sim_now();
    if (L.wr == 0) {
        CHECK_INT(dsched_mutex_unlock(&L.m), 0);
    }
}

static void l_controller(void *a)
{
    (void)a;
    dsched_sleep_until_us(2000);
    if (L.how == LEAVE_SUSPEND) {
        CHECK_INT(dsched_task_suspend(L.w), 0);
        dsched_sleep_until_us(3000);
        dsched_task_resume(L.w);
    } else if (L.how == LEAVE_DELETE) {
        CHECK_INT(dsched_task_delete(L.w), 0);
        sim_poison(L.w);
        L.deleted = true;
    }
}

static void test_the_owner_drops_when_a_waiter_leaves(void)
{
    for (int how = LEAVE_TIMEOUT; how <= LEAVE_DELETE; how++) {
        for (uint32_t seed = 1; seed <= SEEDS; seed++) {
            memset(&L, 0, sizeof L);
            memset(&MON, 0, sizeof MON);
            L.how = (leave_t)how;
            s2_begin(seed);
            dsched_mutex_init(&L.m, false);
            L.o = s2_spawn("o", l_owner, NULL, 10, 0);
            L.w = s2_spawn("w", l_waiter, NULL, 25, LAST_CORE);
            s2_spawn("c", l_controller, NULL, 30, LAST_CORE);
            static const uint64_t at[4] = { 1500, 2700, 3500, 8500 };
            monitor_start(L.o, NULL, NULL, 4, at);
            sim_finish(20000);
            CHECK_INT(MON.lvl[0][0], 25);
            CHECK_INT(MON.lvl[3][0], 10);
            if (how == LEAVE_TIMEOUT) {
                CHECK_INT(L.wr, -DSCHED_ETIMEDOUT);
                CHECK_INT(L.w_at, 2500);
                CHECK_INT(MON.lvl[1][0], 10);
                CHECK_INT(MON.lvl[2][0], 10);
            } else if (how == LEAVE_SUSPEND) {
                CHECK_INT(MON.lvl[1][0], 10);
                /* resumed at 3000 it asks again, and the owner is raised again */
                CHECK_INT(MON.lvl[2][0], 25);
                CHECK_INT(L.wr, 0);
                CHECK_INT(L.w_at, 8000);
            } else {
                CHECK(L.deleted);
                CHECK_INT(MON.lvl[1][0], 10);
                CHECK_INT(MON.lvl[2][0], 10);
            }
            CHECK(L.m.depth == 0);
        }
    }
}

/* --- A chain of more than the limit stops there, and is counted ------------------------------ */

#define CHN 18

static struct {
    dsched_mutex_t m[CHN];
    dsched_task_t *t[CHN];
    int idx[CHN];
    dsched_mutex_t *top;
    int wr;
    uint8_t lv[2][CHN];
    uint32_t hits[2];
} CH;

static void chn_task(void *a)
{
    int i = *(int *)a;
    dsched_sleep_us(10u * (unsigned)i);
    CHECK_INT(dsched_mutex_lock(&CH.m[i], DSCHED_FOREVER), 0);
    if (i > 0) {
        CHECK_INT(dsched_mutex_lock(&CH.m[i - 1], DSCHED_FOREVER), 0);
        CHECK_INT(dsched_mutex_unlock(&CH.m[i - 1]), 0);
    } else {
        dsched_sleep_us(60000);
    }
    CHECK_INT(dsched_mutex_unlock(&CH.m[i]), 0);
}

static void chn_top(void *a)
{
    (void)a;
    dsched_sleep_us(1000);
    CH.wr = dsched_mutex_lock(&CH.m[CHN - 1], 5000);
}

static void chn_sampler(void *a)
{
    (void)a;
    dsched_sleep_until_us(2000);
    for (int i = 0; i < CHN; i++) {
        CH.lv[0][i] = CH.t[i]->level;
    }
    CH.hits[0] = dsched_stats().chain_limit_hits;
    dsched_sleep_until_us(7000);
    for (int i = 0; i < CHN; i++) {
        CH.lv[1][i] = CH.t[i]->level;
    }
    CH.hits[1] = dsched_stats().chain_limit_hits;
}

static void test_a_chain_longer_than_the_limit_stops_and_is_counted(void)
{
    _Static_assert(CHN > DSCHED_MUTEX_CHAIN_MAX + 1, "the chain must be longer than the limit");
    for (uint32_t seed = 1; seed <= 8; seed++) {
        memset(&CH, 0, sizeof CH);
        s2_begin(seed);
        for (int i = 0; i < CHN; i++) {
            dsched_mutex_init(&CH.m[i], false);
            CH.idx[i] = i;
            CH.t[i] = s2_spawn("ch", chn_task, &CH.idx[i], 10, i % NC);
        }
        s2_spawn("top", chn_top, NULL, 30, LAST_CORE);
        s2_spawn("smp", chn_sampler, NULL, 31, LAST_CORE);
        sim_finish(200000);
        /* the mutexes m17 to m2 are followed, sixteen of them: their owners take the level */
        for (int i = CHN - 1; i >= CHN - (int)DSCHED_MUTEX_CHAIN_MAX; i--) {
            CHECK_INT(CH.lv[0][i], 30);
        }
        CHECK_INT(CH.lv[0][1], 10);
        CHECK_INT(CH.lv[0][0], 10);
        CHECK(CH.hits[0] >= 1);
        CHECK_INT(CH.wr, -DSCHED_ETIMEDOUT);
        for (int i = 0; i < CHN; i++) {
            CHECK_INT(CH.lv[1][i], 10);
        }
    }
}

/* --- Ownership goes to the highest waiter, and a recursive mutex gives it up at its last unlock -- */

static struct {
    dsched_mutex_t m;
    seq_t s;
    int ids[3];
} H;

static const uint8_t hlevel[3] = { 12, 20, 15 };

static void h_owner(void *a)
{
    (void)a;
    CHECK_INT(dsched_mutex_lock(&H.m, DSCHED_FOREVER), 0);
    CHECK_INT(dsched_mutex_lock(&H.m, DSCHED_FOREVER), 0);
    dsched_sleep_us(1000);
    CHECK_INT(dsched_mutex_unlock(&H.m), 0);
    dsched_sleep_us(500);
    CHECK_INT(H.s.n, 0);
    CHECK_INT(dsched_mutex_unlock(&H.m), 0);
}

static void h_waiter(void *a)
{
    int id = *(int *)a;
    dsched_sleep_us(100u * (unsigned)(id + 1));
    CHECK_INT(dsched_mutex_lock(&H.m, DSCHED_FOREVER), 0);
    seq_add(&H.s, id);
    sim_work(50);
    CHECK_INT(dsched_mutex_unlock(&H.m), 0);
}

static void test_ownership_goes_to_the_highest_waiter(void)
{
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        memset(&H, 0, sizeof H);
        s2_begin(seed);
        dsched_mutex_init(&H.m, true);
        s2_spawn("o", h_owner, NULL, 10, 0);
        for (int i = 0; i < 3; i++) {
            H.ids[i] = i;
            s2_spawn("w", h_waiter, &H.ids[i], hlevel[i], i % NC);
        }
        sim_finish(10000);
        static const int want[3] = { 1, 2, 0 };
        CHECK_INT(H.s.n, 3);
        for (unsigned i = 0; i < H.s.n && i < 3; i++) {
            CHECK_INT(H.s.v[i], want[i]);
        }
        CHECK(H.s.at[0] == 1500);
    }
}

/* --- Mutual exclusion on several cores ------------------------------------------------------- */

static struct {
    dsched_mutex_t m;
    int in_cs;
    int counter;
    int ids[4];
} X;

static void x_main(void *a)
{
    int id = *(int *)a;
    for (int i = 0; i < 20; i++) {
        CHECK_INT(dsched_mutex_lock(&X.m, DSCHED_FOREVER), 0);
        CHECK_INT(X.in_cs, 0);
        X.in_cs = 1;
        sim_work(7u + (unsigned)id);
        X.counter++;
        X.in_cs = 0;
        CHECK_INT(dsched_mutex_unlock(&X.m), 0);
        sim_work(3);
    }
}

static void test_a_mutex_excludes_tasks_on_all_cores(void)
{
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        memset(&X, 0, sizeof X);
        s2_begin(seed);
        dsched_mutex_init(&X.m, false);
        for (int i = 0; i < 4; i++) {
            X.ids[i] = i;
            sim_spawn("x", x_main, &X.ids[i], 10, i % 2 ? DSCHED_RR : DSCHED_FIFO, i % NC);
        }
        sim_finish(100000);
        CHECK_INT(X.counter, 80);
    }
}

/* --- A mutex whose owner is gone stays held (C2) ---------------------------------------------- */

static struct {
    dsched_mutex_t m;
    dsched_task_t *holder;
    int r[3];
    int wr;
    uint64_t wat;
} O;

static void o_holder(void *a)
{
    (void)a;
    CHECK_INT(dsched_mutex_lock(&O.m, DSCHED_FOREVER), 0);
    dsched_sleep_us(100000);
}

static void o_waiter(void *a)
{
    (void)a;
    dsched_sleep_us(500);
    O.wr = dsched_mutex_lock(&O.m, 3000);
    O.wat = sim_now();
}

static void o_controller(void *a)
{
    (void)a;
    dsched_sleep_us(1000);
    CHECK_INT(dsched_task_delete(O.holder), 0);
    sim_poison(O.holder);
    CHECK(O.m.owner == NULL);
    O.r[0] = dsched_mutex_lock(&O.m, 0);
    O.r[1] = dsched_mutex_unlock(&O.m);
    O.r[2] = dsched_mutex_lock(&O.m, 200);
}

static void test_a_mutex_of_a_deleted_task_stays_held(void)
{
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        memset(&O, 0, sizeof O);
        s2_begin(seed);
        dsched_mutex_init(&O.m, false);
        O.holder = s2_spawn("h", o_holder, NULL, 10, 0);
        s2_spawn("w", o_waiter, NULL, 20, LAST_CORE);
        s2_spawn("c", o_controller, NULL, 25, LAST_CORE);
        sim_finish(20000);
        CHECK_INT(O.r[0], -DSCHED_EBUSY);
        CHECK_INT(O.r[1], -DSCHED_EPERM);
        CHECK_INT(O.r[2], -DSCHED_ETIMEDOUT);
        CHECK_INT(O.wr, -DSCHED_ETIMEDOUT);
        CHECK_INT(O.wat, 3500);
        CHECK(O.m.depth == 1);
    }
}

int main(void)
{
    test_mutex_rules_owner_busy_timeout_and_recursion();
    test_the_owner_takes_the_level_of_the_highest_waiter();
    test_inheritance_follows_a_chain_of_three_mutexes();
    test_the_owner_keeps_the_right_level_when_it_releases_one_of_two();
    test_the_owner_drops_when_a_waiter_leaves();
    test_a_chain_longer_than_the_limit_stops_and_is_counted();
    test_ownership_goes_to_the_highest_waiter();
    test_a_mutex_excludes_tasks_on_all_cores();
    test_a_mutex_of_a_deleted_task_stays_held();
    return t_report("test_dsched_mutex");
}
