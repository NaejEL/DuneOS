/*
 * explore_guard.c — AC19: report any access to the scheduler's shared state made without the lock.
 *
 * The state (dsched_g and the file-level statics, every task block, every object the scenario made
 * with ex_obj) sits on pages of its own. While the running activity holds no lock the pages are
 * PROT_NONE; the simulator opens them at lock (or, on one core, at irq_off) and closes them at unlock.
 * A touch while closed is a SIGSEGV. If the address is a field listed as an unlocked read in
 * "Atomics and unlocked reads" of dsched_internal.h it is let through and counted; any other touch is
 * a violation with the faulting instruction. Either way the instruction is single-stepped (trap flag)
 * and the pages closed again, so one finding does not hide the next.
 *
 * x86-64 Linux only (trap flag, REG_EFL). The task block is covered by one allowance, U2: task_init
 * runs with the guard open (sim.c), so what it writes before publishing the task is not checked.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <ucontext.h>

#include "explore.h"

extern char __dsched_guard_start[], __dsched_guard_end[];
void *ex_arena(size_t *bytes);

typedef struct { void *p; size_t n; } range_t;
static range_t ranges[3];
static volatile bool closed;
static volatile bool stepping;
static unsigned long exempt_hits;
static unsigned long reports;

unsigned long ex_guard_exempt_hits(void) { return exempt_hits; }

static void apply(bool protect)
{
    for (unsigned i = 0; i < 3; i++) {
        if (ranges[i].n != 0) {
            mprotect(ranges[i].p, ranges[i].n, protect ? PROT_NONE : (PROT_READ | PROT_WRITE));
        }
    }
}

static void hook(bool open)
{
    bool want_closed = !open;
    if (want_closed != closed) {
        closed = want_closed;
        apply(closed);
    }
}

static bool in(const void *p, const void *base, size_t n)
{
    return (const char *)p >= (const char *)base && (const char *)p < (const char *)base + n;
}

#define FIELD(a, base, type, member) in((a), (const char *)(base) + offsetof(type, member), sizeof(((type *)0)->member))

static struct { const char *p; size_t n; } extra[16];
static unsigned extra_n;

void ex_guard_exempt_reset(void) { extra_n = 0; }

void ex_guard_exempt_range(const void *p, size_t n)
{
    if (extra_n < 16u) {
        extra[extra_n].p = p;
        extra[extra_n++].n = n;
    }
}

/* One line per entry of "Atomics and unlocked reads" in dsched_internal.h: a field, and whether only reads are let through. */
static bool exempt(const void *a, bool write)
{
    for (unsigned i = 0; i < extra_n; i++) {
        if (in(a, extra[i].p, extra[i].n)) {
            return true;
        }
    }
    if (in(a, &dsched_g, sizeof dsched_g)) {
        for (unsigned c = 0; c < DSCHED_NUM_CORES; c++) {
            const dsched_core_t *k = &dsched_g.core[c];
            if (write) {
                continue;
            }
            if (c == sim_core() && in(a, &k->cur, sizeof k->cur)) {
                return true;                                   /* U1: a core reads its own */
            }
            if (in(a, &k->stamp_us, sizeof k->stamp_us) || in(a, &k->idle_us, sizeof k->idle_us)) {
                return true;                                   /* U5 */
            }
        }
        return !write && (FIELD(a, &dsched_g, dsched_sys_t, hooks) || FIELD(a, &dsched_g, dsched_sys_t, stats));   /* U3, U4 */
    }
    size_t n;
    char *tb = sim_task_blocks(&n);
    if (in(a, tb, n)) {
        const dsched_task_t *t = (const dsched_task_t *)(tb + ((size_t)((const char *)a - tb) / 4096u) * 4096u);
        if (FIELD(a, t, dsched_task_t, user)) {
            return true;                                       /* U2: the backend's word, written by the task itself */
        }
        return !write && (FIELD(a, t, dsched_task_t, name) || FIELD(a, t, dsched_task_t, stack_base) ||
                          FIELD(a, t, dsched_task_t, stack_size) ||                                     /* U2 */
                          FIELD(a, t, dsched_task_t, consumed_us) || FIELD(a, t, dsched_task_t, on_core) ||
                          FIELD(a, t, dsched_task_t, cls.overruns));   /* U5 */
    }
    return false;
}

static void on_segv(int sig, siginfo_t *si, void *uc_)
{
    (void)sig;
    ucontext_t *uc = uc_;
    void *a = si->si_addr;
    bool write = (uc->uc_mcontext.gregs[REG_ERR] & 2) != 0;
    bool ours = false;
    for (unsigned i = 0; i < 3; i++) {
        ours = ours || (ranges[i].n != 0 && in(a, ranges[i].p, ranges[i].n));
    }
    if (!ours || stepping) {
        signal(SIGSEGV, SIG_DFL);
        return;
    }
    if (getenv("EX_GUARD_DEBUG") != NULL) {
        dprintf(2, "segv %p rip %p exempt %d write %d\n", a, (void *)uc->uc_mcontext.gregs[REG_RIP], exempt(a, write), write);
    }
    if (exempt(a, write)) {
        exempt_hits++;
    } else {
        char msg[200];
        snprintf(msg, sizeof msg, "shared scheduler state touched without the lock: address %p, instruction %p (addr2line -f -e <binary>)",
                 a, (void *)uc->uc_mcontext.gregs[REG_RIP]);
        reports++;
        sim_report(msg);
    }
    apply(false);
    stepping = true;
    uc->uc_mcontext.gregs[REG_EFL] |= 0x100;
}

static void on_trap(int sig, siginfo_t *si, void *uc_)
{
    (void)sig;
    (void)si;
    ucontext_t *uc = uc_;
    uc->uc_mcontext.gregs[REG_EFL] &= ~(greg_t)0x100;
    if (stepping) {
        stepping = false;
        if (closed) {
            apply(true);
        }
    }
}

void ex_guard_install(void)
{
    static uint8_t altstack[65536];
    stack_t ss = { .ss_sp = altstack, .ss_size = sizeof altstack };
    sigaltstack(&ss, NULL);
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER;
    sigemptyset(&sa.sa_mask);
    sa.sa_sigaction = on_segv;
    sigaction(SIGSEGV, &sa, NULL);
    sa.sa_sigaction = on_trap;
    sigaction(SIGTRAP, &sa, NULL);
    ranges[0].p = __dsched_guard_start;
    ranges[0].n = (size_t)(__dsched_guard_end - __dsched_guard_start);
    ranges[1].p = sim_task_blocks(&ranges[1].n);
    ranges[2].p = ex_arena(&ranges[2].n);
    sim_guard_hook = hook;
}
