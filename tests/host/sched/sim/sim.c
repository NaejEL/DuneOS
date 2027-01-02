/*
 * sim.c — the simulator: a port of lib/sched on one host thread (see sim.h for the model).
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ucontext.h>

#include "sim.h"
#include "dsched_internal.h"

#define SIM_MAX_STEPS  2000000u
#define SIM_MAX_EVENTS 256u
#define SIM_EXT_QUEUE  16u
#define SIM_HANDLER_STACK 65536u
#define POISON 0xDDu

/* The op after which kernel code runs: the lock (several cores) or the mask (one core). */
#if DSCHED_NUM_CORES > 1
#define KERNEL_ENTRY_OP OP_LOCK
#else
#define KERNEL_ENTRY_OP OP_IRQOFF
#endif

typedef enum { OP_NONE = 0, OP_IRQOFF, OP_RESTORE, OP_WINDOW, OP_LOCK, OP_UNLOCK, OP_IPI, OP_IDLE, OP_WORK } op_t;

static const char *const op_name[] = { "start", "irq_off", "irq_restore", "irq_window", "lock", "unlock", "ipi", "idle_wait", "work" };

typedef struct sim_ctx {
    ucontext_t uc;
    void (*entry)(void *);
    void *arg;
    op_t op;
    uint64_t work_left;
} sim_ctx_t;

_Static_assert(sizeof(sim_ctx_t) <= DSCHED_PORT_CTX_BYTES, "DSCHED_PORT_CTX_BYTES too small for the simulator's context");

typedef enum { H_NONE = 0, H_TIMER, H_EXT, H_IPI, H_SWITCH, H_FIRST } hkind_t;
static const char *const hname[] = { "-", "timer", "ext", "ipi", "switch", "first" };

typedef struct { void (*fn)(void *); void *arg; } ext_t;

typedef struct {
    sim_ctx_t *base;        /* the activity under any handler: boot context, then the current task */
    bool       has_task;    /* base is a task (the core has gone through its first switch) */
    bool       in_handler;
    bool       handler_done;
    hkind_t    hk;
    ext_t      hext;
    void      *next;        /* H_SWITCH: what dsched_switch() returned */
    bool       masked;
    unsigned long takes;
    bool       pend_switch, pend_first, pend_ipi;
    ext_t      ext[SIM_EXT_QUEUE];
    unsigned   ext_n;
    uint64_t   armed;
    uint64_t   busy_until;  /* kernel code in progress: the core spends kernel_cost_us per locked section */
    unsigned long timer_irqs;
    sim_ctx_t  kctx;
    sim_ctx_t  boot;
    _Alignas(16) uint8_t kstack[SIM_HANDLER_STACK];
    _Alignas(16) uint8_t bstack[SIM_HANDLER_STACK];
    _Alignas(16) uint8_t idle_stack[SIM_STACK_BYTES];
} vcore_t;

typedef struct {
    bool used;
    bool poisoned;
    _Alignas(16) uint8_t stack[SIM_STACK_BYTES];
} slot_t;

/* Task blocks, one page each and contiguous, so that the explorer's page guard covers them with one call. */
typedef union { _Alignas(4096) dsched_task_t t; uint8_t page[4096]; } tblk_t;
static tblk_t tblk[SIM_MAX_TASKS];

void *sim_task_blocks(size_t *bytes)
{
    *bytes = sizeof tblk;
    return tblk;
}

typedef struct { uint64_t at; unsigned core; void (*fn)(void *); void *arg; bool done; } event_t;

static struct {
    ucontext_t       driver;
    vcore_t          core[DSCHED_NUM_CORES];
    unsigned         cur;
    sim_ctx_t       *cur_ctx;
    uint64_t         now;
    int              lock_holder;
    bool             started;
    uint64_t         steps;
    uint32_t         rng;
    const char      *replay;
    sim_chooser_t    chooser;
    void            *chooser_user;
    dsched_hooks_t   hooks;
    const dsched_hooks_t *user_hooks;
    uint32_t         reaper_period_us;
    uint32_t         kernel_cost_us;
    const char      *stuck_msg;
    uint64_t         stuck_at;
    unsigned         stuck_n;
    char            *trace;
    size_t           trace_len, trace_cap;
    char            *sched;
    size_t           sched_len, sched_cap;
    const char      *violation;
    event_t          events[SIM_MAX_EVENTS];
    unsigned         n_events;
    bool             panic_abort;
    unsigned long    lock_epoch;
} S;

static slot_t pool[SIM_MAX_TASKS];

void (*sim_guard_hook)(bool open);
void (*sim_run_hook)(bool entering);
static void guard(bool open)
{
    if (sim_guard_hook != NULL) {
        sim_guard_hook(open);
    }
}

static bool holds_lock(unsigned c)
{
#if DSCHED_NUM_CORES > 1
    return S.lock_holder == (int)c;
#else
    (void)c;
    return S.core[0].masked;
#endif
}
static sim_ctx_t *ctx_of_sp(void *sp) { return sp; }

/* --- Trace -------------------------------------------------------------------------------------- */

static void buf_add(char **b, size_t *len, size_t *cap, const char *s, size_t n)
{
    if (*len + n + 1 > *cap) {
        *cap = (*cap ? *cap * 2 : 4096);
        while (*len + n + 1 > *cap) {
            *cap *= 2;
        }
        *b = realloc(*b, *cap);
        if (*b == NULL) {
            abort();
        }
    }
    memcpy(*b + *len, s, n);
    *len += n;
    (*b)[*len] = '\0';
}

static void tracef(const char *fmt, ...)
{
    char line[256];
    int n = snprintf(line, sizeof line, "%010llu ", (unsigned long long)S.now);
    va_list ap;
    va_start(ap, fmt);
    n += vsnprintf(line + n, sizeof line - (size_t)n, fmt, ap);
    va_end(ap);
    if (n > (int)sizeof line - 2) {
        n = (int)sizeof line - 2;
    }
    line[n++] = '\n';
    buf_add(&S.trace, &S.trace_len, &S.trace_cap, line, (size_t)n);
}

void sim_logf(const char *fmt, ...)
{
    char msg[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    tracef("c%u log %s", S.cur, msg);
}

const char *sim_trace(void)     { return S.trace ? S.trace : ""; }
const char *sim_schedule(void)  { return S.sched ? S.sched : ""; }
const char *sim_violation(void) { return S.violation; }
uint64_t sim_now(void)          { return S.now; }
unsigned sim_core(void)         { return S.cur; }
uint64_t sim_steps(void)        { return S.steps; }
unsigned long sim_timer_irqs(unsigned core) { return S.core[core].timer_irqs; }

static void violation(const char *what)
{
    if (S.violation == NULL) {
        S.violation = what;
        tracef("VIOLATION %s", what);
    }
}

bool sim_lock_held(void)
{
#if DSCHED_NUM_CORES > 1
    return S.lock_holder != -1;
#else
    return false;
#endif
}

bool sim_running_handler(void) { return S.core[S.cur].in_handler; }
bool sim_in_locked_section(void) { return S.cur_ctx != NULL && holds_lock(S.cur); }
unsigned long sim_lock_epoch(void) { return S.lock_epoch; }
unsigned long sim_core_lock_takes(void) { return S.core[S.cur].takes; }

void sim_report(const char *msg) { violation(msg); }

unsigned sim_tasks(dsched_task_t **out, unsigned max)
{
    unsigned n = 0;
    for (unsigned i = 0; i < SIM_MAX_TASKS && n < max; i++) {
        if (pool[i].used && !pool[i].poisoned) {
            out[n++] = &tblk[i].t;
        }
    }
    return n;
}

/* --- Parking ------------------------------------------------------------------------------------ */

static void park(op_t op)
{
    sim_ctx_t *c = S.cur_ctx;
    if (c == NULL) {
        return;     /* the test itself, outside any activity: it builds state before the run and never waits */
    }
    c->op = op;
    swapcontext(&c->uc, &S.driver);
}

static vcore_t *me(void) { return &S.core[S.cur]; }

/* --- The port ----------------------------------------------------------------------------------- */

#if DSCHED_NUM_CORES > 1
unsigned dsched_port_core_id(void) { return S.cur; }
#endif

dsched_irq_t dsched_port_irq_off(void)
{
    park(OP_IRQOFF);
    vcore_t *k = me();
    dsched_irq_t old = k->masked ? 1u : 0u;
    k->masked = true;
#if DSCHED_NUM_CORES == 1
    if (old == 0u) {
        S.lock_epoch++;
        k->takes++;
    }
    guard(true);
#endif
    return old;
}

void dsched_port_irq_restore(dsched_irq_t state)
{
    park(OP_RESTORE);
    me()->masked = state != 0u;
    if (state == 0u) {
#if DSCHED_NUM_CORES == 1
        guard(S.cur_ctx == NULL);
#endif
        park(OP_WINDOW);
    }
}

bool dsched_port_in_irq(void) { return me()->in_handler; }

#if DSCHED_NUM_CORES > 1
void dsched_port_lock(void)
{
    park(OP_LOCK);
    if (!me()->masked) {
        violation("lock taken with interrupts on");
    }
    if (S.lock_holder != -1) {
        violation("lock taken while held");
    }
    S.lock_holder = (int)S.cur;
    S.lock_epoch++;
    me()->takes++;
    guard(true);
}

void dsched_port_unlock(void)
{
    park(OP_UNLOCK);
    if (S.lock_holder != (int)S.cur) {
        violation("unlock by a core that does not hold the lock");
    }
    S.lock_holder = -1;
    guard(S.cur_ctx == NULL);
}

void dsched_port_ipi(unsigned core)
{
    park(OP_IPI);
    if (core >= DSCHED_NUM_CORES || !dsched_g.core[core].started) {
        violation("ipi to a core that has not started");
        return;
    }
    S.core[core].pend_ipi = true;
}
#endif

static unsigned long s_clock_reads;
uint64_t dsched_port_now_us(void) { s_clock_reads++; return S.now; }
unsigned long sim_clock_reads(void) { return s_clock_reads; }

void dsched_port_timer_arm(uint64_t deadline_us) { me()->armed = deadline_us; }

static void task_tramp(void)
{
    sim_ctx_t *x = S.cur_ctx;
    x->entry(x->arg);
    dsched_task_exit();
}

void *dsched_port_ctx_init(void *stack, uint32_t size, void (*entry)(void *), void *arg)
{
    uint8_t *top = (uint8_t *)stack + size - DSCHED_PORT_CTX_BYTES;
    sim_ctx_t *x = (sim_ctx_t *)(void *)top;
    memset(x, 0, sizeof *x);
    x->entry = entry;
    x->arg = arg;
    getcontext(&x->uc);
    x->uc.uc_stack.ss_sp = (uint8_t *)stack + 16;
    x->uc.uc_stack.ss_size = size - DSCHED_PORT_CTX_BYTES - 16;
    x->uc.uc_link = &S.driver;
    makecontext(&x->uc, task_tramp, 0);
    return x;
}

void dsched_port_switch_request(void)
{
    vcore_t *k = me();
    if (!k->has_task) {
        k->pend_first = true;
        park(OP_WINDOW);
    } else {
        k->pend_switch = true;
    }
}

static bool timer_due(const vcore_t *k) { return k->armed != UINT64_MAX && k->armed <= S.now; }
static bool any_pending(const vcore_t *k)
{
    return timer_due(k) || k->ext_n > 0 || k->pend_ipi || k->pend_switch || k->pend_first;
}

void dsched_port_idle_wait(void)
{
    park(OP_IDLE);
}

void dsched_port_panic(const char *why)
{
    if (S.cur_ctx != NULL && !S.panic_abort) {
        static char msg[160];
        snprintf(msg, sizeof msg, "panic: %s", why);
        tracef("c%u PANIC %s", S.cur, why);
        violation(msg);
        sim_ctx_t *c = S.cur_ctx;
        swapcontext(&c->uc, &S.driver);
    }
    fprintf(stderr, "dsched panic: %s\nschedule: %s\n", why, sim_schedule());
    fputs(sim_trace(), stderr);
    abort();
}

void sim_work(uint64_t us)
{
    S.cur_ctx->work_left = us;
    park(OP_WORK);
}

#ifdef DSCHED_CHECKS
void dsched_check_locked(const char *fn)
{
#if DSCHED_NUM_CORES > 1
    if (S.lock_holder != (int)S.cur) {
        fprintf(stderr, "dsched: %s without the lock\n", fn);
        violation("a locked function ran without the lock");
    }
#else
    if (!me()->masked) {
        fprintf(stderr, "dsched: %s with interrupts on\n", fn);
        violation("a locked function ran with interrupts on");
    }
#endif
}
#endif

/* --- Tasks -------------------------------------------------------------------------------------- */

static void fill_poison(slot_t *s)
{
    memset(&tblk[s - pool].t, POISON, sizeof tblk[0].t);
    memset(s->stack, POISON, sizeof s->stack);
    s->poisoned = true;
}

void sim_poison(dsched_task_t *t)
{
    guard(true);
    for (unsigned i = 0; i < SIM_MAX_TASKS; i++) {
        if (&tblk[i].t == t) {
            fill_poison(&pool[i]);
            tracef("poison %u", i);
            break;
        }
    }
    guard(S.cur_ctx == NULL || holds_lock(S.cur));
}

static void hook_dead(dsched_task_t *t)
{
    guard(true);
    if (S.user_hooks != NULL && S.user_hooks->task_dead != NULL) {
        S.user_hooks->task_dead(t);
    }
    sim_poison(t);
    guard(holds_lock(S.cur));
}

/* A FREE block is still the reaper's while its dead hook runs (dsched_reap_one). */
static bool being_reaped(const dsched_task_t *t)
{
    for (unsigned i = 0; i < DSCHED_REAP_SLOTS; i++) {
        if (dsched_g.reaping[i] == t) {
            return true;
        }
    }
    return false;
}

dsched_task_t *sim_spawn_cfg(const dsched_task_cfg_t *cfg)
{
    slot_t *s = NULL;
    for (unsigned i = 0; i < SIM_MAX_TASKS && s == NULL; i++) {
        if (!pool[i].used || (tblk[i].t.state == DSCHED_ST_FREE && !being_reaped(&tblk[i].t))) {
            s = &pool[i];
        }
    }
    if (s == NULL) {
        return NULL;
    }
    dsched_task_cfg_t c = *cfg;
    c.stack = s->stack;
    c.stack_size = sizeof s->stack;
    s->poisoned = false;
    guard(true);
    int r = dsched_task_init(&tblk[s - pool].t, &c);
    guard(S.cur_ctx == NULL || holds_lock(S.cur));
    if (r != 0) {
        s->used = false;
        return NULL;
    }
    s->used = true;
    return &tblk[s - pool].t;
}

dsched_task_t *sim_spawn(const char *name, void (*fn)(void *), void *arg, uint8_t level,
                         dsched_policy_t policy, int core)
{
    dsched_task_cfg_t c;
    memset(&c, 0, sizeof c);
    c.name = name;
    c.entry = fn;
    c.arg = arg;
    c.level = level;
    c.policy = (uint8_t)policy;
    c.core = core;
    return sim_spawn_cfg(&c);
}

static void reaper_main(void *arg)
{
    (void)arg;
    for (;;) {
        while (dsched_reap_one()) {
        }
        dsched_sleep_us(S.reaper_period_us);
    }
}

/* --- Events and external interrupts ------------------------------------------------------------- */

void sim_irq(unsigned core, void (*fn)(void *), void *arg)
{
    vcore_t *k = &S.core[core];
    if (k->ext_n < SIM_EXT_QUEUE) {
        k->ext[k->ext_n].fn = fn;
        k->ext[k->ext_n].arg = arg;
        k->ext_n++;
    }
}

void sim_at(uint64_t time_us, unsigned core, void (*fn)(void *), void *arg)
{
    if (S.n_events < SIM_MAX_EVENTS) {
        S.events[S.n_events++] = (event_t){ time_us, core, fn, arg, false };
    }
}

static void fire_events(void)
{
    for (unsigned i = 0; i < S.n_events; i++) {
        if (!S.events[i].done && S.events[i].at <= S.now) {
            S.events[i].done = true;
            sim_irq(S.events[i].core, S.events[i].fn, S.events[i].arg);
        }
    }
}

/* --- Invariants --------------------------------------------------------------------------------- */

static unsigned count_in_rq(const dsched_task_t *t)
{
    unsigned n = 0;
    for (unsigned c = 0; c < DSCHED_NUM_CORES; c++) {
        const dsched_node_t *h = &dsched_g.core[c].rq;
        for (const dsched_node_t *p = h->next; p != h; p = p->next) {
            if (p == &t->link) {
                n++;
            }
        }
    }
    return n;
}

static bool in_queue(unsigned c, const dsched_task_t *t)
{
    const dsched_node_t *h = &dsched_g.core[c].rq;
    for (const dsched_node_t *p = h->next; p != h; p = p->next) {
        if (p == &t->link) {
            return true;
        }
    }
    return false;
}

static unsigned scan_tick;

const char *sim_check_invariants(void)
{
    scan_tick++;
    for (unsigned i = 0; i < SIM_MAX_TASKS; i++) {
        if (!pool[i].used) {
            continue;
        }
        if (pool[i].poisoned) {
            const uint8_t *p = (const uint8_t *)&tblk[i].t;
            for (size_t b = 0; b < sizeof tblk[i].t; b++) {
                if (p[b] != POISON) {
                    return "poisoned task block written";
                }
            }
            /* The 16 KiB stack costs most of a step to scan: every 16th step is enough to see a write to it, which stays. */
            if ((scan_tick & 15u) == 0u) {
                for (size_t b = 0; b < sizeof pool[i].stack; b++) {
                    if (pool[i].stack[b] != POISON) {
                        return "poisoned stack written";
                    }
                }
            }
        }
    }
#if DSCHED_NUM_CORES > 1
    if (S.lock_holder != -1) {
        return NULL;
    }
#endif
    for (unsigned i = 0; i < SIM_MAX_TASKS; i++) {
        if (!pool[i].used || pool[i].poisoned) {
            continue;
        }
        const dsched_task_t *t = &tblk[i].t;
        unsigned n = count_in_rq(t);
        if (t->state == DSCHED_ST_READY && t->on_core == 0u) {
            if (n != 1u) {
                return "a READY task is not in exactly one ready queue";
            }
            if (!in_queue(t->home, t)) {
                return "a READY task is not in its home queue";
            }
        } else if (n != 0u) {
            return "a task that is not READY and off-core sits in a ready queue";
        }
        if (t->on_core != 0u && dsched_g.core[t->on_core - 1u].cur != t) {
            return "on_core names a core that runs another task";
        }
        if (t->state == DSCHED_ST_BLOCKED && t->wait == NULL && t->tq.state != DSCHED_TQ_ARMED && t->on_core == 0u) {
            return "a BLOCKED task waits for nothing";
        }
        if (t->state != DSCHED_ST_BLOCKED && t->tq.state == DSCHED_TQ_ARMED) {
            return "a task that is not BLOCKED has a timeout armed";
        }
        if (t->level != (t->base > t->inh ? t->base : t->inh)) {
            return "level is not max(base, inh)";
        }
    }
    for (unsigned c = 0; c < DSCHED_NUM_CORES; c++) {
        const dsched_core_t *k = &dsched_g.core[c];
        const dsched_node_t *h = &k->rq;
        uint8_t last = 255;
        for (const dsched_node_t *p = h->next; p != h; p = p->next) {
            const dsched_task_t *t = DSCHED_TASK_OF_LINK(p);
            if (t->level > last) {
                return "a ready queue is not ordered by level";
            }
            last = t->level;
            if (t->home != c) {
                return "a task sits in a queue that is not its home";
            }
        }
        uint64_t dl = 0;
        for (const dsched_node_t *p = k->tq.next; p != &k->tq; p = p->next) {
            const dsched_tq_t *e = (const dsched_tq_t *)p;
            if (e->deadline < dl) {
                return "a timer queue is not ordered by deadline";
            }
            dl = e->deadline;
            if (e->state != DSCHED_TQ_ARMED || e->core != c) {
                return "a timer queue entry is not ARMED on its core";
            }
        }
        if (k->started) {
            uint64_t next = k->slice_end;
            /* The timeout of a task that has just gone to sleep, too, is armed by the switch that is on its way. */
            const dsched_node_t *first = k->tq.next;
            if (k->cur != NULL && first == &k->cur->tq.node && k->cur->state != DSCHED_ST_READY && S.core[c].pend_switch) {
                first = first->next;
            }
            if (first != &k->tq && ((const dsched_tq_t *)first)->deadline < next) {
                next = ((const dsched_tq_t *)first)->deadline;
            }
            /* A current task that has left the run state is switched out before anything else runs, and the
             * switch re-arms from the class: until then its events are not the one-shot's business. */
            uint64_t cls = ((k->cur != NULL && k->cur->state != DSCHED_ST_READY) || S.core[c].pend_ipi || S.core[c].pend_switch) ? UINT64_MAX : dsched_class_next_event_locked(c, S.now);
            if (cls < next) {
                next = cls;
            }
            if (next != UINT64_MAX && S.core[c].armed > next && !S.core[c].in_handler) {
                return "a core's one-shot is later than its next event";
            }
            const vcore_t *v = &S.core[c];
            if (!v->in_handler && v->has_task && !v->pend_switch && !v->pend_ipi && !v->pend_first && k->cur != NULL) {
                const dsched_task_t *cur = k->cur;
                const dsched_task_t *head = DSCHED_TASK_OF_LINK(k->rq.next);
                if (cur->state != DSCHED_ST_READY) {
                    return "a core keeps a task that cannot run and no switch is on its way";
                }
                if (k->rq.next != &k->rq && head->level > (k->stolen ? 0u : cur->level)) {
                    return "the head of a ready queue outranks the running task and no switch is on its way";
                }
            }
        }
    }
    return NULL;
}

uint64_t sim_fingerprint(void)
{
    uint64_t h = 1469598103934665603ull;
#define MIX(v) do { h ^= (uint64_t)(v); h *= 1099511628211ull; } while (0)
    MIX(S.now);
    MIX(S.lock_holder);
    for (unsigned c = 0; c < DSCHED_NUM_CORES; c++) {
        const vcore_t *k = &S.core[c];
        const sim_ctx_t *a = k->in_handler ? &k->kctx : k->base;
        MIX(a != NULL ? (uint64_t)a->op : 99u);
        MIX(a != NULL ? a->work_left : 0u);
        if (a != NULL) {
            for (unsigned r = 0; r < 23u; r++) {
                MIX(a->uc.uc_mcontext.gregs[r]);
            }
            const uint8_t *sp = (const uint8_t *)(uintptr_t)a->uc.uc_mcontext.gregs[REG_RSP];
            for (unsigned i = 0; i < 256u; i++) {
                MIX(sp[i]);
            }
        }
        MIX((uint64_t)k->masked | (uint64_t)k->in_handler << 1 | (uint64_t)k->pend_switch << 2 | (uint64_t)k->pend_first << 3 |
            (uint64_t)k->pend_ipi << 4 | (uint64_t)k->ext_n << 8 | (uint64_t)k->hk << 16);
        MIX(k->armed);
        MIX(k->busy_until > S.now ? k->busy_until - S.now : 0u);
    }
#undef MIX
    return h;
}

const char *sim_check_stuck(void)
{
    for (unsigned c = 0; c < DSCHED_NUM_CORES; c++) {
        if (S.core[c].busy_until > S.now) {
            return NULL;    /* a core is still inside a call: what it is about to do may be the wake-up */
        }
    }
    for (unsigned c = 0; c < DSCHED_NUM_CORES; c++) {
        const vcore_t *k = &S.core[c];
        const dsched_core_t *dc = &dsched_g.core[c];
        const sim_ctx_t *a = k->in_handler ? &k->kctx : k->base;
        if (!dc->started || k->in_handler || a == NULL || a->op != OP_IDLE || any_pending(k)) {
            continue;
        }
        const dsched_task_t *head = DSCHED_TASK_OF_LINK(dc->rq.next);
        /* The queue always holds the idle task, but the sentinel of an empty one is not a task: its `level` field lies past the sentinel. */
        if (dc->rq.next != &dc->rq && head->level > 0u) {
            return "a core sleeps with a ready task in its queue and no interrupt on its way";
        }
#if DSCHED_NUM_CORES > 1
        if (dsched_place_stealable_locked(c)) {
            return "a core sleeps while a task it may run waits in another core's queue and no interrupt is on its way";
        }
#endif
    }
    return NULL;
}

/* --- Choosing ----------------------------------------------------------------------------------- */

static uint32_t rng_next(void)
{
    uint32_t x = S.rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    S.rng = x;
    return x;
}

static int default_choose(unsigned n, const sim_action_t *a, void *user)
{
    (void)a;
    (void)user;
    if (n == 1) {
        return 0;
    }
    if (S.replay != NULL && *S.replay != '\0') {
        char *end;
        long v = strtol(S.replay, &end, 10);
        S.replay = *end == ',' ? end + 1 : end;
        return (int)(v < 0 || v >= (long)n ? 0 : v);
    }
    return (int)(rng_next() % n);
}

/* --- Driver ------------------------------------------------------------------------------------- */

static bool deliverable(const vcore_t *k)
{
    if (k->in_handler || k->base == NULL) {
        return false;
    }
    if (k->pend_first) {
        return true;
    }
    if (k->masked) {
        return false;
    }
    return timer_due(k) || k->ext_n > 0 || k->pend_ipi || k->pend_switch;
}

static bool steppable(const vcore_t *k)
{
    const sim_ctx_t *a = k->in_handler ? &k->kctx : k->base;
    if (a == NULL || k->busy_until > S.now) {
        return false;
    }
    switch (a->op) {
    case OP_LOCK:
        return S.lock_holder == -1;
    case OP_WORK:
        return a->work_left == 0;
    case OP_IDLE:
        return any_pending(k);
    default:
        return true;
    }
}

static void handler_tramp(void)
{
    unsigned c = S.cur;
    vcore_t *k = &S.core[c];
    switch (k->hk) {
    case H_TIMER:
        k->armed = UINT64_MAX;
        dsched_on_timer();
        break;
    case H_IPI:
        dsched_on_ipi();
        break;
    case H_EXT:
        k->hext.fn(k->hext.arg);
        break;
    case H_SWITCH:
    case H_FIRST:
        k->next = dsched_switch(k->hk == H_FIRST ? NULL : k->base);
        break;
    default:
        break;
    }
    k->handler_done = true;
}

static void boot_tramp(void)
{
    unsigned c = S.cur;
    dsched_start(S.core[c].idle_stack, SIM_STACK_BYTES);
}

static void deliver(unsigned c)
{
    vcore_t *k = &S.core[c];
    if (k->pend_first) {
        k->pend_first = false;
        k->hk = H_FIRST;
    } else if (timer_due(k)) {
        k->hk = H_TIMER;
        k->timer_irqs++;
    } else if (k->ext_n > 0) {
        k->hk = H_EXT;
        k->hext = k->ext[0];
        for (unsigned i = 1; i < k->ext_n; i++) {
            k->ext[i - 1] = k->ext[i];
        }
        k->ext_n--;
    } else if (k->pend_ipi) {
        k->pend_ipi = false;
        k->hk = H_IPI;
    } else {
        k->pend_switch = false;
        k->hk = H_SWITCH;
    }
    tracef("c%u irq %s", c, hname[k->hk]);
    k->in_handler = true;
    k->handler_done = false;
    k->masked = true;
    sim_ctx_t *x = &k->kctx;
    memset(x, 0, sizeof *x);
    getcontext(&x->uc);
    x->uc.uc_stack.ss_sp = k->kstack;
    x->uc.uc_stack.ss_size = sizeof k->kstack;
    x->uc.uc_link = &S.driver;
    makecontext(&x->uc, handler_tramp, 0);
}

static void finish_handler(unsigned c)
{
    vcore_t *k = &S.core[c];
    k->in_handler = false;
    k->handler_done = false;
    k->masked = false;
    if (k->hk == H_SWITCH || k->hk == H_FIRST) {
        k->base = ctx_of_sp(k->next);
        k->has_task = true;
        const dsched_task_t *cur = dsched_g.core[c].cur;
        tracef("c%u run %s", c, cur != NULL && cur->name != NULL ? cur->name : "?");
    }
    k->hk = H_NONE;
}

static void run_activity(unsigned c)
{
    vcore_t *k = &S.core[c];
    sim_ctx_t *a = k->in_handler ? &k->kctx : k->base;
    S.cur = c;
    S.cur_ctx = a;
    op_t op = a->op;
    if (op != OP_NONE) {
        tracef("c%u %s", c, op_name[op]);
    }
    guard(holds_lock(c));
    if (sim_run_hook != NULL) {
        sim_run_hook(true);
    }
    swapcontext(&S.driver, &a->uc);
    if (sim_run_hook != NULL) {
        sim_run_hook(false);
    }
    guard(true);
    S.cur_ctx = NULL;
    if (S.kernel_cost_us != 0u && op == KERNEL_ENTRY_OP) {
        k->busy_until = S.now + S.kernel_cost_us;
    }
    if (k->in_handler && k->handler_done) {
        finish_handler(c);
    }
}

static bool local_op(op_t op) { return op == OP_IRQOFF || op == OP_RESTORE || op == OP_UNLOCK || op == OP_IDLE; }

static unsigned collect(sim_action_t *acts)
{
    unsigned n = 0;
    for (unsigned c = 0; c < DSCHED_NUM_CORES; c++) {
        const vcore_t *k = &S.core[c];
        if (deliverable(k)) {
            acts[n].kind = SIM_DELIVER;
            acts[n].core = c;
            acts[n].local = true;
            acts[n].locked = false;
            n++;
        } else if (steppable(k)) {
            const sim_ctx_t *a = k->in_handler ? &k->kctx : k->base;
            acts[n].kind = SIM_STEP;
            acts[n].core = c;
            acts[n].local = local_op(a->op);
            acts[n].locked = a->op == OP_LOCK;
            n++;
        }
    }
    return n;
}

static void record_choice(unsigned n, int idx)
{
    if (n > 1) {
        char b[16];
        int l = snprintf(b, sizeof b, "%s%d", S.sched_len ? "," : "", idx);
        buf_add(&S.sched, &S.sched_len, &S.sched_cap, b, (size_t)l);
    }
}

static void start_cores(void)
{
    if (S.started) {
        return;
    }
    S.started = true;
    for (unsigned c = 0; c < DSCHED_NUM_CORES; c++) {
        vcore_t *k = &S.core[c];
        sim_ctx_t *b = &k->boot;
        getcontext(&b->uc);
        b->uc.uc_stack.ss_sp = k->bstack;
        b->uc.uc_stack.ss_size = sizeof k->bstack;
        b->uc.uc_link = &S.driver;
        makecontext(&b->uc, boot_tramp, 0);
        k->base = b;
        k->masked = true;
    }
    if (S.reaper_period_us != 0u) {
        sim_spawn("reaper", reaper_main, NULL, DSCHED_LEVEL_TIMER_SERVICE, DSCHED_FIFO, DSCHED_CORE_ANY);
    }
}

static uint64_t next_event_time(void)
{
    uint64_t next = UINT64_MAX;
    for (unsigned c = 0; c < DSCHED_NUM_CORES; c++) {
        const vcore_t *k = &S.core[c];
        const sim_ctx_t *a = k->in_handler ? &k->kctx : k->base;
        if (a != NULL && a->op == OP_WORK && a->work_left > 0 && S.now + a->work_left < next) {
            next = S.now + a->work_left;
        }
        if (k->armed != UINT64_MAX && k->armed > S.now && k->armed < next) {
            next = k->armed;
        }
        if (k->busy_until > S.now && k->busy_until < next) {
            next = k->busy_until;
        }
    }
    for (unsigned i = 0; i < S.n_events; i++) {
        if (!S.events[i].done && S.events[i].at > S.now && S.events[i].at < next) {
            next = S.events[i].at;
        }
    }
    return next;
}

static void advance_to(uint64_t to)
{
    uint64_t dt = to - S.now;
    for (unsigned c = 0; c < DSCHED_NUM_CORES; c++) {
        vcore_t *k = &S.core[c];
        sim_ctx_t *a = k->in_handler ? &k->kctx : k->base;
        if (a != NULL && a->op == OP_WORK && a->work_left > 0) {
            a->work_left = a->work_left > dt ? a->work_left - dt : 0;
        }
    }
    S.now = to;
    fire_events();
}

bool sim_step_once(void)
{
    start_cores();
    fire_events();
    sim_action_t acts[DSCHED_NUM_CORES];
    unsigned n = collect(acts);
    if (n == 0) {
        return false;
    }
    int idx = S.chooser(n, acts, S.chooser_user);
    if (idx < 0 || idx >= (int)n) {
        idx = 0;
    }
    record_choice(n, idx);
    S.steps++;
    if (acts[idx].kind == SIM_DELIVER) {
        deliver(acts[idx].core);
    } else {
        run_activity(acts[idx].core);
    }
    const char *v = sim_check_invariants();
    if (v == NULL) {
        /* Not only when everything is quiet: a core that spins (a stop waiting for a core, at no cost) keeps the run from ever being quiet.
         * Another core may be one step from its notification, so the same stuck state has to last 64 steps with time standing still. */
        const char *stuck = S.lock_holder == -1 ? sim_check_stuck() : NULL;
        if (stuck == NULL || stuck != S.stuck_msg || S.now != S.stuck_at) {
            S.stuck_n = 0;
        }
        S.stuck_msg = stuck;
        S.stuck_at = S.now;
        if (stuck != NULL && ++S.stuck_n > 64u) {
            v = stuck;
        }
    }
    if (v != NULL) {
        violation(v);
    }
    return true;
}

sim_stop_t sim_run_until(uint64_t limit_us)
{
    start_cores();
    uint64_t steps_at_time = 0;
    uint64_t last_time = S.now;
    for (;;) {
        if (S.violation != NULL) {
            return SIM_STOP_VIOLATION;
        }
        if (sim_step_once()) {
            if (S.now != last_time) {
                last_time = S.now;
                steps_at_time = 0;
            }
            if (++steps_at_time > SIM_MAX_STEPS) {
                return SIM_STOP_LIVELOCK;
            }
            continue;
        }
        const char *stuck = sim_check_stuck();
        if (stuck != NULL) {
            violation(stuck);
            return SIM_STOP_VIOLATION;
        }
        if (S.now >= limit_us) {
            return SIM_STOP_TIME;
        }
        uint64_t t = next_event_time();
        if (t == UINT64_MAX && limit_us == UINT64_MAX) {
            return SIM_STOP_QUIET;
        }
        advance_to(t < limit_us ? t : limit_us);
        if (t >= limit_us) {
            return SIM_STOP_TIME;
        }
    }
}

/* --- Reset -------------------------------------------------------------------------------------- */

void sim_reset(const sim_cfg_t *cfg)
{
    guard(true);
    free(S.trace);
    free(S.sched);
    memset(&S, 0, sizeof S);
    for (unsigned i = 0; i < SIM_MAX_TASKS; i++) {
        pool[i].used = false;
        pool[i].poisoned = false;
        memset(&tblk[i].t, 0, sizeof tblk[i].t);
    }
    S.lock_holder = -1;
    S.rng = (cfg->seed ^ 0x9E3779B9u) | 1u;
    for (int i = 0; i < 8; i++) {
        rng_next();
    }
    S.replay = cfg->replay;
    S.chooser = cfg->chooser != NULL ? cfg->chooser : default_choose;
    S.chooser_user = cfg->chooser_user;
    S.user_hooks = cfg->hooks;
    S.reaper_period_us = cfg->reaper_period_us;
    S.kernel_cost_us = cfg->kernel_cost_us;
    if (cfg->hooks != NULL) {
        S.hooks = *cfg->hooks;
    }
    S.hooks.task_dead = hook_dead;
    for (unsigned c = 0; c < DSCHED_NUM_CORES; c++) {
        S.core[c].armed = UINT64_MAX;
    }
    dsched_init(&S.hooks);
}
