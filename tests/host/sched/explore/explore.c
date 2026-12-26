/*
 * explore.c — see explore.h.
 */
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "explore.h"
#include "dsched_internal.h"

#define MAX_DEPTH 6000u

typedef struct {
    unsigned     n;
    sim_action_t acts[8];
    unsigned     chosen;      /* index into acts */
    unsigned     sleep;       /* cores whose pending action need not be run here: another order covers it */
    unsigned     done;        /* cores whose action was already explored at this node, before `chosen` */
    int          pre;         /* preemptions made before this node */
    unsigned     last_core;
    bool         has_last;
    bool         last_enabled;
    unsigned     run;         /* steps in a row by last_core */
} node_t;

static struct {
    unsigned        prefix_len;
    unsigned        depth;
    unsigned        last_core;
    bool            has_last;
    unsigned        run;           /* steps in a row by last_core */
    bool            kfair;         /* kernel code takes virtual time: a core that spins on another is bounded (see allowed()) */
    int             preempt;
    ex_opts_t       opts;
    bool            random;
    uint32_t        rng;
    jmp_buf         out;
    bool            pruned;
    bool            cut;           /* a bound other than the preemption bound removed a choice (fairness run, depth) */
    bool            fair_cut;      /* a schedule that starves an enabled core for FAIR_RUN steps was left out (weak fairness) */
    bool            cut_pre;       /* the preemption bound removed a choice, or a repeated state was pruned under it */
    bool            failed;
    char            msg[200];
    uint64_t        steps;
    const char     *replay;
    uint64_t        run_fp[256];
    bool            run_alt;       /* some point of the repeating stretch offered another core */
    unsigned        run_len;
    uint64_t        stutters;
    node_t          nodes[MAX_DEPTH];   /* last: the runs clear everything before it */
} X;
#define X_HEAD (offsetof(__typeof__(X), nodes))

/* A scenario that uses freed memory crashes the process: say which schedule, then stop. */
#include <signal.h>
#include <unistd.h>

void ex_crash_report(void)
{
    static const char head[] = "FAIL crash: a scheduler object or task was used after it was destroyed\n  schedule: ";
    if (write(2, head, sizeof head - 1u) < 0) {
        _exit(1);
    }
    const char *sch = sim_schedule();
    if (write(2, sch, strlen(sch)) < 0) {
        _exit(1);
    }
    if (write(2, "\n", 1) < 0) {
        _exit(1);
    }
    _exit(1);
}

static void on_crash(int sig)
{
    (void)sig;
    ex_crash_report();
}

void ex_crash_install(void)
{
    static uint8_t altstack[65536];
    stack_t ss = { .ss_sp = altstack, .ss_size = sizeof altstack };
    sigaltstack(&ss, NULL);
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_flags = SA_ONSTACK;
    sa.sa_handler = on_crash;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGBUS, &sa, NULL);
}

/* --- Storage for scheduler objects ------------------------------------------------------------ */

static _Alignas(4096) uint8_t arena[64u * 4096u];
static size_t arena_used;

void *ex_obj(size_t bytes)
{
    size_t pages = (bytes + 4095u) / 4096u;
    if (arena_used + pages * 4096u > sizeof arena) {
        fprintf(stderr, "ex_obj: arena full\n");
        abort();
    }
    void *p = arena + arena_used;
    memset(p, 0, pages * 4096u);
    arena_used += pages * 4096u;
    return p;
}

static _Alignas(4096) uint8_t stack_pool[4][SIM_STACK_BYTES];
static unsigned stack_used;

void *ex_stack(void)
{
    if (stack_used >= 4u) {
        sim_report("explorer: out of scenario stacks");
        return stack_pool[0];
    }
    return stack_pool[stack_used++];
}

void *ex_arena(size_t *bytes)
{
    *bytes = sizeof arena;
    return arena;
}

/* --- Invariants beyond the simulator's (AC18) ------------------------------------------------- */

static bool in_list(const dsched_node_t *head, const dsched_node_t *n)
{
    unsigned guard = 0;
    for (const dsched_node_t *p = head->next; p != head; p = p->next) {
        if (p == n) {
            return true;
        }
        if (++guard > 4096u) {
            return false;
        }
    }
    return false;
}

/* A task a waker handed its result keeps `wait` and is in no list (DSCHED_WK_HANDED). */
static bool in_a_wait_list(const dsched_task_t *t)
{
    return t->wait != NULL && (t->wait_kind & DSCHED_WK_HANDED) == 0u;
}

static const char *check_places(dsched_task_t *t)
{
    unsigned places = 0;
    for (unsigned c = 0; c < DSCHED_NUM_CORES; c++) {
        if (in_list(&dsched_g.core[c].rq, &t->link)) {
            places++;
        }
    }
    if (in_list(&dsched_g.zombies, &t->link)) {
        places++;
    }
    bool in_wait = false;
    if (in_a_wait_list(t)) {
        in_wait = in_list(&t->wait->head, &t->link);
        if (!in_wait) {
            return "a task names a wait list that does not hold it";
        }
        places++;
    }
    if (places > 1u) {
        return "a task is in more than one place";
    }
    if (places == 0u && dsched_node_linked(&t->link)) {
        return "a task is linked in a list nobody knows";
    }
    if (t->state == DSCHED_ST_ZOMBIE && in_a_wait_list(t)) {
        return "a zombie waits in a list";
    }
    if (t->state == DSCHED_ST_SUSPENDED && (in_a_wait_list(t) || t->tq.state == DSCHED_TQ_ARMED)) {
        return "a suspended task waits or has a timeout";
    }
    if (in_a_wait_list(t)) {
        uint8_t last = 255;
        unsigned guard = 0;
        for (const dsched_node_t *p = t->wait->head.next; p != &t->wait->head; p = p->next) {
            const dsched_task_t *w = DSCHED_TASK_OF_LINK(p);
            if (w->level > last) {
                return "a wait list is not ordered by level";
            }
            last = w->level;
            if (++guard > 4096u) {
                return "a wait list does not end";
            }
        }
    }
    return NULL;
}

static const char *check_inherit(const dsched_task_t *t)
{
    uint8_t want = 0;
    unsigned guard = 0;
    for (const dsched_mutex_t *m = t->held; m != NULL; m = m->next_held) {
        if (m->owner != t) {
            return "a task lists a mutex it does not own";
        }
        const dsched_task_t *w = dsched_waitq_first(&m->wq);
        if (w != NULL && w->level > want) {
            want = w->level;
        }
        if (++guard > 64u) {
            return "a held-mutex list does not end";
        }
    }
    if (t->inh != want) {
        return "inherited level is not the highest waiter of the mutexes held";
    }
    return NULL;
}

void ex_unguarded_begin(void)
{
    if (sim_guard_hook != NULL) {
        sim_guard_hook(true);
    }
}

void ex_unguarded_end(void)
{
    if (sim_guard_hook != NULL) {
        sim_guard_hook(false);
    }
}

static const char *ex_check(void)
{
    if (sim_lock_held()) {
        return NULL;
    }
    dsched_task_t *ts[SIM_MAX_TASKS];
    unsigned n = sim_tasks(ts, SIM_MAX_TASKS);
    for (unsigned i = 0; i < n; i++) {
        if (ts[i]->state == DSCHED_ST_FREE) {
            continue;
        }
        const char *m = check_places(ts[i]);
        if (m == NULL && ts[i]->on_core != 0u && (ts[i]->allowed & (1u << (ts[i]->on_core - 1u))) == 0u &&
            (ts[i]->flags & DSCHED_TF_IDLE) == 0u) {
            m = "a task runs on a core outside its allowed set";
        }
        if (m == NULL) {
            m = check_inherit(ts[i]);
        }
        if (m != NULL) {
            return m;
        }
    }
    return NULL;
}

/* --- Choosing ---------------------------------------------------------------------------------- */

static bool independent(const sim_action_t *a, const sim_action_t *b)
{
    return a->core != b->core && ((a->local && b->local) || (a->local && b->locked) || (a->locked && b->local));
}

static bool is_preempt(const node_t *nd, unsigned core)
{
    return nd->has_last && nd->last_enabled && core != nd->last_core;
}

/* With kernel code taking virtual time a core that waits for another (delete of a task running elsewhere) never repeats a
 * state, so the depth-first order would stay on it. After this many steps in a row it leaves; the line then says `fair`: every schedule in which no enabled core is starved ran. */
#define FAIR_RUN 192u

static bool allowed(const node_t *nd, unsigned idx, bool *cut)
{
    if (X.kfair && nd->has_last && nd->last_enabled && nd->run >= FAIR_RUN && nd->acts[idx].core == nd->last_core && nd->n > 1) {
        (void)cut;
        X.fair_cut = true;
        return false;
    }
    if (X.opts.max_preempt < 0) {
        return true;
    }
    if (nd->pre + (is_preempt(nd, nd->acts[idx].core) ? 1 : 0) > X.opts.max_preempt) {
        X.cut_pre = true;
        return false;
    }
    return true;
}

static uint32_t rng_next(void)
{
    uint32_t x = X.rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return X.rng = x;
}

/* A schedule that calls the core on a handle the scenario's own task already gave back: no rule covers it, so the run is dropped. */
void ex_discard_run(void)
{
    X.pruned = true;
    longjmp(X.out, 1);
}

static void fail_now(const char *msg)
{
    X.failed = true;
    snprintf(X.msg, sizeof X.msg, "%s", msg);
    longjmp(X.out, 1);
}

static uint64_t fnv(uint64_t h, const void *p, size_t n)
{
    const uint8_t *b = p;
    for (size_t i = 0; i < n; i++) {
        h ^= b[i];
        h *= 1099511628211ull;
    }
    return h;
}

/* What a step can change that a later step can see: the simulator's flags, the scheduler's state, every
 * task block and every scheduler object of the scenario. A core's own stack is not in it. */
static uint64_t fingerprint(void)
{
    uint64_t h = sim_fingerprint();
    h = fnv(h, &dsched_g, sizeof dsched_g);
    dsched_task_t *ts[SIM_MAX_TASKS];
    unsigned n = sim_tasks(ts, SIM_MAX_TASKS);
    for (unsigned i = 0; i < n; i++) {
        h = fnv(h, ts[i], sizeof *ts[i]);
    }
    h = fnv(h, arena, arena_used);
    return h;
}

static int chooser(unsigned n, const sim_action_t *acts, void *user)
{
    (void)user;
    const char *v = ex_check();
    if (v != NULL) {
        fail_now(v);
    }
    X.steps++;
    if (X.random) {
        return n == 1 ? 0 : (int)(rng_next() % n);
    }
    if (X.replay != NULL) {
        if (n == 1) {
            return 0;
        }
        char *end;
        long v = strtol(X.replay, &end, 10);
        X.replay = *end == ',' ? end + 1 : end;
        return (int)(v < 0 || v >= (long)n ? 0 : v);
    }
    {
        /* The same core, alone, back to a state it has already been in: it spins. Another order covers
         * everything it could reach, so this path is cut; with nothing else to run it is a livelock. */
        uint64_t fp = fingerprint();
        unsigned me = 0;
        bool have = false;
        for (unsigned i = 0; i < n; i++) {
            if (X.has_last && acts[i].core == X.last_core) {
                me = i;
                have = true;
            }
        }
        (void)me;
        if (!have) {
            X.run_len = 0;
            X.run_alt = false;
        }
        if (n > 1) {
            X.run_alt = true;
        }
        for (unsigned i = 0; have && i < X.run_len; i++) {
            if (X.run_fp[i] == fp) {
                if (!X.run_alt) {
                    fail_now("livelock: a core repeats the same state and nothing else can run");
                }
                X.stutters++;
                X.pruned = true;
                X.cut_pre = X.cut_pre || X.opts.max_preempt >= 0;
                longjmp(X.out, 1);
            }
        }
        if (X.run_len < 256u) {
            X.run_fp[X.run_len++] = fp;
        }
    }
    unsigned d = X.depth;
    if (d >= MAX_DEPTH) {
        X.cut = true;
        X.pruned = true;
        longjmp(X.out, 1);
    }
    X.depth++;
    node_t *nd = &X.nodes[d];
    if (d < X.prefix_len) {
        bool same = nd->n == n;
        for (unsigned i = 0; same && i < n; i++) {
            same = nd->acts[i].kind == acts[i].kind && nd->acts[i].core == acts[i].core;
        }
        if (!same) {
            fail_now("the run is not deterministic: the same prefix gave other actions");
        }
    } else {
        nd->n = n;
        memcpy(nd->acts, acts, n * sizeof acts[0]);
        nd->done = 0;
        nd->pre = X.preempt;
        nd->has_last = X.has_last;
        nd->last_core = X.last_core;
        nd->run = X.run;
        nd->last_enabled = false;
        for (unsigned i = 0; i < n; i++) {
            if (X.has_last && acts[i].core == X.last_core) {
                nd->last_enabled = true;
            }
        }
        nd->sleep = 0;
        if (X.opts.sleep_sets && d > 0) {
            const node_t *p = &X.nodes[d - 1];
            const sim_action_t *a = &p->acts[p->chosen];
            unsigned pool = p->sleep | p->done;
            for (unsigned i = 0; i < p->n; i++) {
                if (((pool >> p->acts[i].core) & 1u) != 0u && independent(&p->acts[i], a)) {
                    nd->sleep |= 1u << p->acts[i].core;
                }
            }
        }
        bool found = false;
        for (unsigned i = 0; i < n && !found; i++) {
            if (((nd->sleep >> acts[i].core) & 1u) == 0u && allowed(nd, i, &X.cut)) {
                nd->chosen = i;
                found = true;
            }
        }
        if (!found) {
            X.pruned = true;
            X.depth = d;
            longjmp(X.out, 1);
        }
    }
    unsigned core = nd->acts[nd->chosen].core;
    X.run = X.has_last && core == X.last_core ? X.run + 1u : 1u;
    if (X.has_last && core != X.last_core) {
        X.run_len = 0;
        X.run_alt = false;
    }
    if (is_preempt(nd, core)) {
        X.preempt++;
    }
    X.has_last = true;
    X.last_core = core;
    return (int)nd->chosen;
}

/* --- One run ----------------------------------------------------------------------------------- */

static void copy_tail(ex_result_t *r)
{
    const char *tr = sim_trace();
    size_t len = strlen(tr);
    size_t from = len > sizeof r->trace_tail - 1u ? len - (sizeof r->trace_tail - 1u) : 0;
    const char *nl = strchr(tr + from, '\n');
    if (from > 0 && nl != NULL) {
        from = (size_t)(nl - tr) + 1u;
    }
    snprintf(r->trace_tail, sizeof r->trace_tail, "%s", tr + from);
}

static void fill_failure(ex_result_t *r)
{
    r->failed = true;
    snprintf(r->message, sizeof r->message, "%s", X.msg);
    snprintf(r->replay, sizeof r->replay, "%s", sim_schedule());
    copy_tail(r);
}

/* 0 = ran to the end, 1 = failed, 2 = pruned or cut */
static int run_one(const ex_scenario_t *sc, const char *replay)
{
    X.failed = false;
    X.pruned = false;
    X.depth = 0;
    X.preempt = 0;
    X.has_last = false;
    X.run = 0;
    arena_used = 0;
    stack_used = 0;
    ex_guard_exempt_reset();
    sim_cfg_t c;
    memset(&c, 0, sizeof c);
    c.chooser = chooser;
    c.hooks = sc->hooks;
    c.kernel_cost_us = getenv("EX_KCOST") != NULL ? (uint32_t)atoi(getenv("EX_KCOST")) : sc->kcost_us;
    X.kfair = c.kernel_cost_us != 0u;
    X.replay = replay;
    sim_reset(&c);
    if (setjmp(X.out) != 0) {
        return X.failed ? 1 : 2;
    }
    sc->setup();
    sim_stop_t st = sim_run_until(sc->limit_us);
    if (st == SIM_STOP_VIOLATION) {
        snprintf(X.msg, sizeof X.msg, "%s", sim_violation());
        return 1;
    }
    if (st != SIM_STOP_TIME) {
        snprintf(X.msg, sizeof X.msg, "run stopped before its time: %s", st == SIM_STOP_LIVELOCK ? "livelock" : "quiet");
        return 1;
    }
    if (sc->account) {
        dsched_task_t *ts[SIM_MAX_TASKS];
        unsigned n = sim_tasks(ts, SIM_MAX_TASKS);
        uint64_t total = 0;
        for (unsigned i = 0; i < n; i++) {
            total += ts[i]->consumed_us;
        }
        for (unsigned c = 0; c < DSCHED_NUM_CORES; c++) {
            total += dsched_g.core[c].idle_us + (sim_now() - dsched_g.core[c].stamp_us);
        }
        if (total != (uint64_t)DSCHED_NUM_CORES * sim_now()) {
            snprintf(X.msg, sizeof X.msg, "consumed time plus idle time is %llu us, cores x elapsed is %llu us",
                     (unsigned long long)total, (unsigned long long)DSCHED_NUM_CORES * sim_now());
            return 1;
        }
    }
    const char *f = sc->final();
    if (f != NULL) {
        snprintf(X.msg, sizeof X.msg, "%s", f);
        return 1;
    }
    return 0;
}

static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

void ex_dfs(const ex_scenario_t *sc, const ex_opts_t *o, ex_result_t *r)
{
    memset(r, 0, sizeof *r);
    memset(&X, 0, X_HEAD);
    X.opts = *o;
    X.random = false;
    X.cut = false;
    X.cut_pre = false;
    X.fair_cut = false;
    X.prefix_len = 0;
    double t0 = now_s();
    bool capped = false;
    for (;;) {
        int rc = run_one(sc, NULL);
        r->steps += sim_steps();
        if (rc == 1) {
            fill_failure(r);
            return;
        }
        if (rc == 0) {
            r->runs++;
        } else {
            r->pruned++;
        }
        if ((o->max_runs != 0 && r->runs + r->pruned >= o->max_runs) ||
            (o->max_seconds > 0 && now_s() - t0 > o->max_seconds)) {
            capped = true;
            break;
        }
        unsigned d = X.depth;
        bool more = false;
        while (d > 0 && !more) {
            d--;
            node_t *nd = &X.nodes[d];
            nd->done |= 1u << nd->acts[nd->chosen].core;
            for (unsigned i = 0; i < nd->n; i++) {
                unsigned cb = 1u << nd->acts[i].core;
                if (((nd->sleep | nd->done) & cb) == 0u && allowed(nd, i, &X.cut)) {
                    nd->chosen = i;
                    more = true;
                    break;
                }
            }
            if (more) {
                X.prefix_len = d + 1u;
            }
        }
        if (!more) {
            break;
        }
    }
    r->complete = !capped && !X.cut;
    r->fair = X.fair_cut;
    r->exhaustive = r->complete && !X.cut_pre;
}

void ex_random(const ex_scenario_t *sc, uint64_t runs, uint32_t seed, ex_result_t *r)
{
    memset(r, 0, sizeof *r);
    for (uint64_t i = 0; i < runs; i++) {
        memset(&X, 0, X_HEAD);
        X.random = true;
        X.rng = (seed + (uint32_t)i * 2654435761u) | 1u;
        for (int k = 0; k < 6; k++) {
            rng_next();
        }
        int rc = run_one(sc, NULL);
        r->steps += sim_steps();
        if (rc == 1) {
            fill_failure(r);
            return;
        }
        r->runs++;
    }
}

bool ex_replay(const ex_scenario_t *sc, const char *replay, ex_result_t *r)
{
    memset(r, 0, sizeof *r);
    memset(&X, 0, X_HEAD);
    int rc = run_one(sc, replay);
    if (rc == 1) {
        fill_failure(r);
        return true;
    }
    r->runs = 1;
    return false;
}
