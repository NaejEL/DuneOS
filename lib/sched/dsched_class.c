/*
 * dsched_class.c — classes, budgets, weights, placement, accounting (ADR 086, SPEC-SCHED-01 S3).
 *
 * Three kinds of task, told apart by their level (dsched.h):
 *   trusted  every other level from 2 up (services 2-31, timer service 40, radio 128-159): FIFO or RR, no
 *            budget, never demoted. Levels between the named ranges are accepted as trusted.
 *   hard     levels 64-95: FIFO or RR with a budget per window. A task that spends it is demoted: it runs
 *            as an ordinary task, behind every ordinary task that is not demoted, until its window ends.
 *   ordinary level 1: ordered by weighted consumed time (cls.vtime), Linux's weights.
 *
 * Budget windows (Q2 a). A window opens when the task first runs, or runs again after its window ended,
 * and lasts period_us; the whole budget comes back when it ends. Only a running task is charged. A task
 * that is not running keeps what it has left, so a loop that waits several times per period shares one
 * budget. The end of the window is kept on 48 bits (window_end_us and window_end_hi) and compared with a
 * signed 48-bit difference, so a window may be as long as 2^31 us and a task asleep for hours finds it over.
 *
 * A demoted task is watched for the end of its window wherever it is. Running or queued (at level 1 or at an
 * inherited level): the core's timer. Blocked in a wait list: its timeout entry is armed at the end of the
 * window when that comes first, and the task is woken as if by a timeout; the object loops of dsched_sync.c
 * ask again with their own deadline, so it comes back in the list at its restored level. A task in a wait
 * list never changes level through a window.
 *
 * The demotion is made by the timer (dsched_class_tick_locked), never at a switch-out: that is where the
 * hook is called from, once per overrun, with the lock released. A task whose budget is spent at a
 * switch-out because the timer was late is left with 1 us, and the next tick demotes it.
 *
 * Private bits of cls.flags: CLS_WAS_RR (restore RR, not FIFO, at the end of a demotion) and CLS_NEW (an
 * ordinary task that was never queued: its first queueing clamps its credit). cls.spare holds the level
 * of a hard task for the end of a demotion.
 */
#include "dsched_internal.h"

#define CLS_WAS_RR   0x04u
#define CLS_NEW      0x08u

#define HARD_LEVEL(t)  ((t)->cls.spare)

/* 2^32 / weight, nice -20 to 19, where weight is 1024 at nice 0 and one step of nice is a factor of 1.25,
 * both rounded. Made by nice_table.py; test_dsched_fair recomputes the rule and compares. A running
 * ordinary task gains (consumed * wmult) >> 22 of vtime: its consumed time at nice 0 (wmult 2^22). */
const uint32_t dsched_class_wmult[40] = {
    48357,    60447,    75558,    94447,    118058,
    147573,   184468,   230590,  288233,    360286,
    450348,   562979,   703632,  879576,    1099582,
    1374390,  1717987,  2147484, 2684355,   3355443,
    4194304,  5244160,  6557202, 8196502,   10250519,
    12782641, 16025997, 19976592, 24970740, 31350126,
    39045157, 48806447, 61356676, 76695845, 95443718,
    119304647, 148102321, 186737709, 238609294, 286331153,
};

static inline bool is_hard(const dsched_task_t *t)       { return t->cls.budget_us != 0u; }
static inline bool is_demoted(const dsched_task_t *t)    { return (t->cls.flags & DSCHED_CF_DEMOTED) != 0u; }
static inline bool is_idle(const dsched_task_t *t)       { return (t->flags & DSCHED_TF_IDLE) != 0u; }
static inline bool vless(uint64_t a, uint64_t b)         { return (int64_t)(a - b) < 0; }

static inline uint64_t weighted(const dsched_task_t *t, uint64_t d)
{
    /* Rounded up: a run shorter than a unit of its weight (nice -20, 80 us) counted nothing, and a task that
     * a faster preemptor interrupts every time then never fell behind its peer. */
    return (d * dsched_class_wmult[t->cls.nice + 20] + ((1ull << 22) - 1u)) >> 22;
}

/* --- Task configuration ----------------------------------------------------------------------- */

#define DSCHED_TICK_PROMOTIONS 4u
#define DSCHED_TICK_VISITS     8u

#define W48_MASK  0xFFFFFFFFFFFFull

static inline uint64_t window_end_raw(const dsched_task_t *t)
{
    return ((uint64_t)t->cls.window_end_hi << 32) | t->cls.window_end_us;
}

static inline void window_end_set(dsched_task_t *t, uint64_t end)
{
    t->cls.window_end_us = (uint32_t)end;
    t->cls.window_end_hi = (uint16_t)(end >> 32);
}

/* The end is kept on 48 bits (8.9 years of microseconds) and compared with a signed 48-bit difference, so a
 * task that sleeps for hours still finds its window over. */
static inline int64_t window_diff(const dsched_task_t *t, uint64_t now)
{
    uint64_t d = (window_end_raw(t) - now) & W48_MASK;
    return (int64_t)(d ^ (1ull << 47)) - (int64_t)(1ull << 47);
}

int dsched_class_task_init(dsched_task_t *t, const dsched_task_cfg_t *cfg)
{
    uint8_t lv = cfg->level;
    bool ordinary = cfg->policy == DSCHED_ORDINARY;
    bool trusted = false;
    bool hard = false;

    if (cfg->policy > DSCHED_ORDINARY || ordinary != (lv == DSCHED_LEVEL_ORDINARY)) {
        return -DSCHED_EINVAL;
    }
    if (ordinary) {
        if (cfg->nice < -20 || cfg->nice > 19) {
            return -DSCHED_EINVAL;
        }
    } else if (lv >= DSCHED_LEVEL_HARD_MIN && lv <= DSCHED_LEVEL_HARD_MAX) {
        hard = true;
    } else if (lv >= DSCHED_LEVEL_SERVICE_MIN) {
        trusted = true;
    } else {
        return -DSCHED_EINVAL;
    }

    uint32_t period = cfg->period_us != 0u ? cfg->period_us : DSCHED_BUDGET_PERIOD_US;
    if (hard) {
        if (cfg->budget_us == 0u || cfg->budget_us > period || period > 0x7FFFFFFFu) {
            return -DSCHED_EINVAL;
        }
    } else if (cfg->budget_us != 0u) {
        return -DSCHED_EINVAL;
    }

    bool any = !DSCHED_CORE_VALID(cfg->core);
    unsigned home = 0;
#if DSCHED_NUM_CORES > 1
    home = any ? (cfg->role == DSCHED_ROLE_IO ? DSCHED_ROLE_CORE_IO : DSCHED_ROLE_CORE_APP) : (unsigned)cfg->core;
#endif
    uint8_t all = (uint8_t)((1u << DSCHED_NUM_CORES) - 1u);
    uint8_t allowed = cfg->allowed ? (uint8_t)(cfg->allowed & all) : (any ? all : (uint8_t)(1u << home));
    if (allowed == 0u || !(allowed & (1u << home))) {
        return -DSCHED_EINVAL;
    }

    t->base = lv;
    t->level = lv;
    t->policy = cfg->policy;
    t->home = (uint8_t)home;
    t->allowed = allowed;
    if (allowed != (uint8_t)(1u << home)) {
        t->flags = (uint8_t)(t->flags | DSCHED_TF_ANY);
    }
    t->cls.nice = ordinary ? cfg->nice : 0;
    t->cls.flags = trusted ? DSCHED_CF_TRUSTED : 0u;
    if (ordinary) {
        t->cls.flags = (uint8_t)(t->cls.flags | CLS_NEW);
    }
    if (hard) {
        t->cls.budget_us = cfg->budget_us;
        t->cls.period_us = period;
        t->cls.left_us = cfg->budget_us;
        window_end_set(t, dsched_port_now_us() + period);
        HARD_LEVEL(t) = lv;
    }
    return 0;
}

/* --- Order of the ordinary class ---------------------------------------------------------------- */

bool dsched_class_before(const dsched_task_t *a, const dsched_task_t *b)
{
    bool da = is_demoted(a);
    bool db = is_demoted(b);
    if (da != db) {
        return db;
    }
    return vless(a->cls.vtime, b->cls.vtime);
}

/* The tasks of level 1 are the tail of a ready queue, ahead of the idle task. Walked from the tail. */
static dsched_node_t *ord_start(const dsched_core_t *k)
{
    dsched_node_t *n = k->rq.prev;
    if (n != &k->rq && is_idle(DSCHED_TASK_OF_LINK(n))) {
        n = n->prev;
    }
    return n;
}

static dsched_task_t *ord_task(const dsched_core_t *k, const dsched_node_t *n)
{
    if (n == &k->rq) {
        return NULL;
    }
    dsched_task_t *p = DSCHED_TASK_OF_LINK(n);
    return p->level > DSCHED_LEVEL_ORDINARY ? NULL : p;
}

#define FOR_ORDINARY(k, n, p) \
    for ((n) = ord_start(k); ((p) = ord_task((k), (n))) != NULL; (n) = (n)->prev)

/* --- Windows, demotion -------------------------------------------------------------------------- */

static inline bool window_lapsed(const dsched_task_t *t, uint64_t now)
{
    return window_diff(t, now) <= 0;
}

static inline uint64_t window_end_abs(const dsched_task_t *t, uint64_t now)
{
    return now + (uint64_t)window_diff(t, now);
}

/* The whole budget back. A task still inside its windows keeps their grid; one that was away starts a
 * new window now. */
static void refill(dsched_task_t *t, uint64_t now)
{
    uint64_t end = window_end_abs(t, now) + t->cls.period_us;
    if (end <= now) {
        end = now + t->cls.period_us;
    }
    t->cls.left_us = t->cls.budget_us;
    window_end_set(t, end);
}

static void restore_hard(dsched_task_t *t)
{
    t->base = (uint8_t)HARD_LEVEL(t);
    t->policy = (t->cls.flags & CLS_WAS_RR) ? DSCHED_RR : DSCHED_FIFO;
    t->cls.flags = (uint8_t)(t->cls.flags & ~(DSCHED_CF_DEMOTED | CLS_WAS_RR));
}

/* t is in no queue and no wait list (current, or being woken): its level is set here. */
static void promote_direct(dsched_task_t *t)
{
    restore_hard(t);
    t->level = t->base > t->inh ? t->base : t->inh;
}

/* t is in a ready queue, or current on a core. */
static void promote_queued(dsched_task_t *t)
{
    restore_hard(t);
    dsched_setlevel_locked(t);
}

static inline bool in_wait_list(const dsched_task_t *t)
{
    return t->state == DSCHED_ST_BLOCKED && t->wait != NULL;
}

static void demote(dsched_task_t *t)
{
    t->cls.overruns++;
    if (t->policy == DSCHED_RR) {
        t->cls.flags = (uint8_t)(t->cls.flags | CLS_WAS_RR);
    }
    t->cls.flags = (uint8_t)(t->cls.flags | DSCHED_CF_DEMOTED);
    t->base = DSCHED_LEVEL_ORDINARY;
    t->policy = DSCHED_ORDINARY;
    dsched_setlevel_locked(t);
}

/* --- Accounting ----------------------------------------------------------------------------------- */

static void charge(dsched_core_t *k, dsched_task_t *t, uint64_t now)
{
    uint64_t d = now - k->stamp_us;
    k->stamp_us = now;
    if (is_idle(t)) {
        k->idle_us += d;
        return;
    }
    t->consumed_us += d;
    if (t->policy == DSCHED_ORDINARY) {
        t->cls.vtime += weighted(t, d);
    }
    if (is_hard(t) && !is_demoted(t)) {
        t->cls.left_us = d >= t->cls.left_us ? 0u : t->cls.left_us - (uint32_t)d;
    }
}

/* Smallest vtime among the other ordinary tasks that compete on core c, the running one brought up to
 * `now`. false when there is none. */
static bool min_vtime(unsigned c, const dsched_task_t *self, uint64_t now, uint64_t *out)
{
    const dsched_core_t *k = dsched_core(c);
    bool have = false;
    uint64_t ref = 0;
    const dsched_task_t *cur = k->cur;
    if (cur != NULL && cur != self && cur->policy == DSCHED_ORDINARY && !is_demoted(cur) && !is_idle(cur)) {
        ref = cur->cls.vtime + weighted(cur, now - k->stamp_us);
        have = true;
    }
    const dsched_node_t *n;
    const dsched_task_t *p;
    FOR_ORDINARY(k, n, p) {
        if (p != self && !is_demoted(p) && (!have || vless(p->cls.vtime, ref))) {
            ref = p->cls.vtime;
            have = true;
        }
    }
    *out = ref;
    return have;
}

/* A task that was away, is new, or comes from another core's queue is within one slice of its weight of
 * the others, above and below: credit for having slept is limited, and so is the debt of a long history,
 * which would otherwise keep a shell off the core for as long as the history is long. */
static void credit_clamp(dsched_task_t *t, unsigned c, uint64_t now)
{
    uint64_t ref;
    if (t->policy != DSCHED_ORDINARY || is_demoted(t) || !min_vtime(c, t, now, &ref)) {
        return;
    }
    uint64_t lim = weighted(t, DSCHED_SLICE_US);
    int64_t d = (int64_t)(t->cls.vtime - ref);
    if (d < -(int64_t)lim) {
        t->cls.vtime = ref - lim;
    } else if (d > (int64_t)lim) {
        t->cls.vtime = ref + lim;
    }
}

static void window_check(dsched_task_t *t, uint64_t now)
{
    if (is_hard(t) && window_lapsed(t, now)) {
        refill(t, now);
        if (is_demoted(t)) {
            promote_direct(t);
        }
    }
}

void dsched_class_switch_out_locked(unsigned c, dsched_task_t *t, uint64_t now)
{
    charge(dsched_core(c), t, now);
    if (is_hard(t)) {
        if (window_lapsed(t, now)) {
            if (in_wait_list(t)) {
                dsched_wake_locked(t, DSCHED_WAKE_TIMEOUT, NULL);
            } else {
                window_check(t, now);
            }
        } else if (!is_demoted(t) && t->cls.left_us == 0u) {
            t->cls.left_us = 1u;
        } else if (is_demoted(t) && in_wait_list(t)) {
            uint64_t end = window_end_abs(t, now);
            if (t->tq.state != DSCHED_TQ_ARMED || end < t->tq.deadline) {
                dsched_tq_remove_locked(&t->tq);
                dsched_tq_insert_locked(&t->tq, end);
            }
        }
    }
    if (t->home != c && t->state == DSCHED_ST_READY) {
        credit_clamp(t, t->home, now);
    }
}

void dsched_class_switch_in_locked(unsigned c, dsched_task_t *t, uint64_t now)
{
    dsched_core(c)->stamp_us = now;
    window_check(t, now);
}

void dsched_class_wake_locked(dsched_task_t *t, uint64_t now)
{
    window_check(t, now);
    credit_clamp(t, t->home, now);
}

/* --- The timer ------------------------------------------------------------------------------------ */

/* The earliest end of the window of a demoted hard task of this core's ready queue is kept in `dem_next`: a
 * lower bound, set by the queue insertion and made exact by each tick, which is the only place that walks the
 * queue. A bound that is too early costs one timer interrupt. */
void dsched_class_enqueued_locked(dsched_task_t *t)
{
    if (is_hard(t) && is_demoted(t) && !is_idle(t)) {
        dsched_core_t *k = dsched_core(t->home);
        uint64_t e = window_end_abs(t, dsched_port_now_us());
        if (e < k->dem_next) {
            k->dem_next = e;
        }
    }
}

uint64_t dsched_class_next_event_locked(unsigned c, uint64_t now)
{
    const dsched_core_t *k = dsched_core(c);
    const dsched_task_t *t = k->cur;
    uint64_t next = UINT64_MAX;
    if (t != NULL && !is_idle(t) && is_hard(t)) {
        next = window_end_abs(t, now);
        if (!is_demoted(t) && k->stamp_us + t->cls.left_us < next) {
            next = k->stamp_us + t->cls.left_us;
        }
    }
    if (k->dem_cur != NULL) {
        return now;
    }
    return k->dem_next < next ? k->dem_next : next;
}

dsched_task_t *dsched_class_tick_locked(unsigned c, uint64_t now)
{
    dsched_core_t *k = dsched_core(c);
    dsched_task_t *t = k->cur;
    dsched_task_t *over = NULL;
    if (t != NULL) {
        charge(k, t, now);
        if (!is_idle(t) && is_hard(t)) {
            if (window_lapsed(t, now)) {
                bool was = is_demoted(t);
                if (was && in_wait_list(t)) {
                    dsched_wake_locked(t, DSCHED_WAKE_TIMEOUT, NULL);
                } else {
                    refill(t, now);
                    if (was) {
                        promote_queued(t);
                    }
                }
            } else if (!is_demoted(t) && t->cls.left_us == 0u) {
                demote(t);
                t->flags = (uint8_t)(t->flags | DSCHED_TF_TAIL);
                dsched_port_switch_request();
                over = t;
            }
        }
    }
    /* The windows of the demoted tasks of the queue are looked at when the lower bound says one may have ended.
     * The walk takes DSCHED_TICK_VISITS nodes and at most DSCHED_TICK_PROMOTIONS promotions per hold and goes on
     * at the next timer interrupt, which dsched_class_next_event_locked() announces at once; `dem_next` collects
     * the earliest end met on the way, and the insertions of the queue add to it as always. */
    if (k->dem_cur == NULL) {
        if (now < k->dem_next) {
            return over;
        }
        k->dem_next = UINT64_MAX;
        k->dem_cur = k->rq.next;
    }
    dsched_task_t *lapsed[DSCHED_TICK_PROMOTIONS];
    unsigned nl = 0;
    unsigned seen = 0;
    dsched_node_t *n = k->dem_cur;
    for (; n != &k->rq && seen < DSCHED_TICK_VISITS && nl < DSCHED_TICK_PROMOTIONS; n = n->next, seen++) {
        dsched_task_t *p = DSCHED_TASK_OF_LINK(n);
        if (is_idle(p) || !is_hard(p) || !is_demoted(p)) {
            continue;
        }
        if (!window_lapsed(p, now)) {
            uint64_t e = window_end_abs(p, now);
            k->dem_next = e < k->dem_next ? e : k->dem_next;
        } else {
            lapsed[nl++] = p;
        }
    }
    k->dem_cur = n == &k->rq ? NULL : n;
    for (unsigned i = 0; i < nl; i++) {
        refill(lapsed[i], now);
        promote_queued(lapsed[i]);
    }
    return over;
}

/* --- Placement ------------------------------------------------------------------------------------- */

#if DSCHED_NUM_CORES > 1
/* The highest ready task of another core's queue that is marked "any" and that core c may run. Of equals the
 * first one met wins, and the walk starts after the core that the last steal of c took from, so that equal tasks
 * of several busy cores each get their turn on an idle core instead of the lowest numbered core's always. */
static dsched_task_t *find_steal(unsigned c)
{
    dsched_task_t *best = NULL;
    unsigned first = dsched_core(c)->steal_next;
    for (unsigned i = 0; i < DSCHED_NUM_CORES; i++) {
        unsigned o = (first + i) % DSCHED_NUM_CORES;
        const dsched_core_t *k = dsched_core(o);
        if (o == c) {
            continue;
        }
        for (dsched_node_t *n = k->rq.next; n != &k->rq; n = n->next) {
            dsched_task_t *p = DSCHED_TASK_OF_LINK(n);
            if (is_idle(p)) {
                break;
            }
            if ((p->flags & DSCHED_TF_ANY) && (p->allowed & (1u << c))) {
                if (best == NULL || p->level > best->level) {
                    best = p;
                }
                break;
            }
        }
    }
    return best;
}

bool dsched_place_stealable_locked(unsigned c)
{
    return find_steal(c) != NULL;
}

dsched_task_t *dsched_place_steal_locked(unsigned c)
{
    dsched_task_t *t = find_steal(c);
    if (t != NULL) {
        dsched_g.core[c].steal_next = (uint8_t)((t->home + 1u) % DSCHED_NUM_CORES);
        dsched_rq_remove_locked(t);
        credit_clamp(t, c, dsched_port_now_us());
    }
    return t;
}
#endif

#if DSCHED_NUM_CORES > 1
/* The level of the task core c would steal, 0 when there is none. */
uint8_t dsched_place_steal_level_locked(unsigned c)
{
    const dsched_task_t *t = find_steal(c);
    return t != NULL ? t->level : 0u;
}
#endif

/* A task of the "any" kind that waits in its home queue must not wait while a core that may take it is idle,
 * or runs a stolen task that it should share with, or yield to. For every such core the offer is the first
 * "any" task of the queue that the core may run, and the core is told, because a core already on its way to
 * another task finds nothing to steal and goes back to sleep, and two wakes in a row must not count on the core
 * the first one told. A core is not told of the task at the head of the queue while the home core is about to
 * take it itself: that is true now, and is asked again at every change of the queue or of the current task,
 * which is where it could stop being true. One walk of the queue serves every core. */
void dsched_place_offer_locked(unsigned home)
{
#if DSCHED_NUM_CORES > 1
    const dsched_core_t *h = dsched_core(home);
    unsigned open = 0;
    for (unsigned c = 0; c < DSCHED_NUM_CORES; c++) {
        const dsched_core_t *k = dsched_core(c);
        if (c != home && k->started && k->cur != NULL && (is_idle(k->cur) || k->stolen)) {
            open |= 1u << c;
        }
    }
    unsigned me = dsched_this_core();
    for (const dsched_node_t *n = h->rq.next; open != 0u && n != &h->rq; n = n->next) {
        const dsched_task_t *p = DSCHED_TASK_OF_LINK(n);
        if (is_idle(p)) {
            break;
        }
        if (!(p->flags & DSCHED_TF_ANY)) {
            continue;
        }
        unsigned may = open & p->allowed;
        if (may == 0u) {
            continue;
        }
        if (n == h->rq.next && h->started && dsched_needs_switch_locked(home)) {
            open &= ~may;
            continue;
        }
        for (unsigned c = 0; c < DSCHED_NUM_CORES; c++) {
            const dsched_core_t *k = dsched_core(c);
            if ((may & (1u << c)) == 0u) {
                continue;
            }
            if (!is_idle(k->cur) && (k->cur->level > p->level || (k->cur->level == p->level && k->slice_end != UINT64_MAX))) {
                continue;
            }
            open &= ~(1u << c);
            if (c == me) {
                /* This core is the one running the offer: what an interrupt would find is decided here. */
                if (dsched_needs_switch_locked(c)) {
                    dsched_port_switch_request();
                } else {
                    dsched_timer_rearm_locked(c);
                }
            } else {
                dsched_g.stats.ipis++;
                dsched_port_ipi(c);
            }
        }
    }
#else
    (void)home;
#endif
}

void dsched_place_notify_locked(dsched_task_t *t)
{
    if (t->cls.flags & CLS_NEW) {
        t->cls.flags = (uint8_t)(t->cls.flags & ~CLS_NEW);
        uint64_t before = t->cls.vtime;
        credit_clamp(t, t->home, dsched_port_now_us());
        if (t->cls.vtime != before) {
            dsched_rq_remove_locked(t);
            dsched_rq_insert_locked(t, false);
        }
    }
    dsched_notify_locked(t->home);
}

/* --- Readings --------------------------------------------------------------------------------------- */

/* Up to now, the interval being run included, so that the consumed time of every task plus the idle time
 * of every core is the time that passed. Under the lock: the 64-bit values are written in two halves, and a
 * reading that keeps no lock can tear, or miss a carry. */
uint64_t dsched_task_consumed_us(const dsched_task_t *t)
{
    dsched_irq_t s = dsched_lock();
    uint64_t v = t->consumed_us;
    if (t->on_core != 0u && !is_idle(t)) {
        uint64_t st = dsched_core(t->on_core - 1u)->stamp_us;
        uint64_t now = dsched_port_now_us();
        if (now > st) {
            v += now - st;
        }
    }
    dsched_unlock(s);
    return v;
}

uint64_t dsched_core_idle_us(unsigned core)
{
    const dsched_core_t *k = dsched_core(core);
    dsched_irq_t s = dsched_lock();
    uint64_t v = k->idle_us;
    if (k->cur != NULL && is_idle(k->cur)) {
        uint64_t now = dsched_port_now_us();
        if (now > k->stamp_us) {
            v += now - k->stamp_us;
        }
    }
    dsched_unlock(s);
    return v;
}

uint32_t dsched_task_overruns(const dsched_task_t *t)
{
    dsched_irq_t s = dsched_lock();
    uint32_t n = t->cls.overruns;
    dsched_unlock(s);
    return n;
}
