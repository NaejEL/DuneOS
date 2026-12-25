/*
 * lock_profile.c — AC22: the longest locked section of each call, with 32 ready tasks, 32 timers and 32
 * waiters. x86-64 Linux only.
 *
 * The simulator runs the real core. The process single-steps itself (trap flag); each step taken while the
 * running activity holds the scheduler lock is one instruction of a locked section, and its address goes into
 * a histogram. Task blocks and scenario objects sit on pages of their own; they are kept PROT_NONE and every
 * first touch inside a section is counted: the number of list nodes (and heads) the section visited. The
 * Python side (figures.py) classifies the instructions of the histogram into loads and stores from the
 * disassembly of this very binary.
 *
 * Output, one line each:   SECTION <label> <instructions> <nodes>
 *                          RIPS <label> <hex addr>:<count> ...      (the worst section of that label)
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

#include "sim.h"
#include "dsched_internal.h"

#define NC DSCHED_SIM_CORES
#define MAX_LABELS 40
#define MAX_RIPS 4096

static _Alignas(4096) uint8_t arena[96u * 4096u];
static size_t arena_used;

static void *obj(size_t n)
{
    size_t pages = (n + 4095u) / 4096u;
    void *p = arena + arena_used;
    memset(p, 0, pages * 4096u);
    arena_used += pages * 4096u;
    return p;
}

typedef struct { uintptr_t rip; unsigned n; } rip_t;

typedef struct {
    char     name[40];
    unsigned worst_instr;
    unsigned worst_nodes;
    unsigned sections;
    rip_t    rips[MAX_RIPS];
    unsigned rip_n;
} label_t;

static label_t labels[MAX_LABELS];
static unsigned label_n;
static const char *volatile cur_label = "setup";

static unsigned long sec_id;
static bool sec_open;
static unsigned sec_instr, sec_nodes;
static label_t *sec_label;
static rip_t sec_rips[MAX_RIPS];
static unsigned sec_rip_n;
static uintptr_t pages_seen[256];
static unsigned pages_seen_n;
static uintptr_t reprotect;
static void *tblk_base;
static size_t tblk_len;
static volatile bool measuring;

static label_t *label_of(const char *name)
{
    for (unsigned i = 0; i < label_n; i++) {
        if (strcmp(labels[i].name, name) == 0) {
            return &labels[i];
        }
    }
    if (label_n >= MAX_LABELS) {
        abort();
    }
    snprintf(labels[label_n].name, sizeof labels[label_n].name, "%s", name);
    return &labels[label_n++];
}

static void finish_section(void)
{
    if (!sec_open) {
        return;
    }
    sec_open = false;
    label_t *l = sec_label;
    l->sections++;
    if (sec_instr > l->worst_instr) {
        l->worst_instr = sec_instr;
        l->worst_nodes = sec_nodes;
        l->rip_n = sec_rip_n;
        memcpy(l->rips, sec_rips, sizeof(rip_t) * sec_rip_n);
    }
}

static bool node_page(uintptr_t a)
{
    return ((a >= (uintptr_t)tblk_base && a < (uintptr_t)tblk_base + tblk_len) || (a >= (uintptr_t)arena && a < (uintptr_t)arena + sizeof arena));
}

static void on_segv(int sig, siginfo_t *si, void *uc_)
{
    (void)sig;
    ucontext_t *uc = uc_;
    uintptr_t a = (uintptr_t)si->si_addr;
    if (!node_page(a)) {
        signal(SIGSEGV, SIG_DFL);
        return;
    }
    uintptr_t page = a & ~(uintptr_t)4095u;
    if (measuring && sim_in_locked_section() && sec_open) {
        bool seen = false;
        for (unsigned i = 0; i < pages_seen_n; i++) {
            seen = seen || pages_seen[i] == page;
        }
        if (!seen && pages_seen_n < 256u) {
            pages_seen[pages_seen_n++] = page;
            sec_nodes++;
        }
    }
    mprotect((void *)page, 4096, PROT_READ | PROT_WRITE);
    reprotect = page;
    uc->uc_mcontext.gregs[REG_EFL] |= 0x100;
}

static void on_trap(int sig, siginfo_t *si, void *uc_)
{
    (void)sig;
    (void)si;
    ucontext_t *uc = uc_;
    if (reprotect != 0) {
        mprotect((void *)reprotect, 4096, PROT_NONE);
        reprotect = 0;
    }
    if (!measuring) {
        uc->uc_mcontext.gregs[REG_EFL] &= ~(greg_t)0x100;
        return;
    }
    if (sim_in_locked_section()) {
        unsigned long id = sim_lock_epoch();
        if (!sec_open || id != sec_id) {
            finish_section();
            sec_open = true;
            sec_id = id;
            sec_instr = 0;
            sec_nodes = 0;
            sec_rip_n = 0;
            pages_seen_n = 0;
            sec_label = label_of(dsched_port_in_irq() ? "(interrupt handlers)" : (const char *)cur_label);
        }
        sec_instr++;
        uintptr_t rip = (uintptr_t)uc->uc_mcontext.gregs[REG_RIP];
        unsigned i = 0;
        while (i < sec_rip_n && sec_rips[i].rip != rip) {
            i++;
        }
        if (i == sec_rip_n && sec_rip_n < MAX_RIPS) {
            sec_rips[sec_rip_n].rip = rip;
            sec_rips[sec_rip_n].n = 0;
            sec_rip_n++;
        }
        if (i < sec_rip_n) {
            sec_rips[i].n++;
        }
    }
    /* TF stays set in the interrupted context: the next instruction traps again. */
}

static void tf_set(void)
{
    __asm__ volatile("pushfq\n\torq $0x100, (%%rsp)\n\tpopfq\n\t" ::: "memory", "cc");
}

static void tf_clear(void)
{
    __asm__ volatile("pushfq\n\tandq $~0x100, (%%rsp)\n\tpopfq\n\t" ::: "memory", "cc");
}

static dsched_task_t *volatile measurer_task;
static bool stepping;

static void run_hook(bool entering)
{
    if (entering) {
        stepping = measuring && (sim_running_handler() || dsched_g.core[sim_core()].cur == measurer_task);
        if (stepping) {
            mprotect(tblk_base, tblk_len, PROT_NONE);
            mprotect(arena, sizeof arena, PROT_NONE);
            tf_set();
        }
    } else if (stepping) {
        tf_clear();
        mprotect(tblk_base, tblk_len, PROT_READ | PROT_WRITE);
        mprotect(arena, sizeof arena, PROT_READ | PROT_WRITE);
        reprotect = 0;
        stepping = false;
    }
}

/* Called by the measuring task itself: from the next instruction on, the steps are counted. */
static void step_on(void)
{
    if (getenv("LP_NOSTEP") != NULL) {
        return;
    }
    measurer_task = dsched_g.core[sim_core()].cur;
    measuring = true;
    stepping = true;
    mprotect(tblk_base, tblk_len, PROT_NONE);
    mprotect(arena, sizeof arena, PROT_NONE);
    tf_set();
}

static void step_off(void)
{
    tf_clear();
    mprotect(tblk_base, tblk_len, PROT_READ | PROT_WRITE);
    mprotect(arena, sizeof arena, PROT_READ | PROT_WRITE);
    measuring = false;
}

/* ---------------------------------------------------------------------------------------------------- */

#define FILL 32

static dsched_sem_t *s_wait, *s_other;
static dsched_timer_t *timers[FILL + 1];
static dsched_evgrp_t *evg;

static dsched_task_t *svc;
static dsched_mutex_t *chain_m[20];
static int chain_depth;

static void filler(void *x) { (void)x; sim_work(100000000u); }
static void waiter(void *x) { (void)x; (void)dsched_sem_take(s_wait, DSCHED_FOREVER); sim_work(100000000u); }
static void evwaiter(void *x) { (void)x; (void)dsched_evgrp_wait(evg, 1u, false, false, DSCHED_FOREVER, NULL); sim_work(100000000u); }
static void tcb(void *x) { (void)x; }
static void newcomer(void *x) { (void)x; }

static void chain_task(void *x)
{
    int i = (int)(intptr_t)x;
    (void)dsched_mutex_lock(chain_m[i], DSCHED_FOREVER);
    if (i == 0) {
        dsched_sleep_us(100000000u);
    } else {
        dsched_sleep_us(100u + (uint64_t)i * 20u);
        (void)dsched_mutex_lock(chain_m[i - 1], DSCHED_FOREVER);
    }
}

static void measurer(void *x)
{
    (void)x;
    dsched_sleep_us(2000);
    step_on();

    cur_label = "task_init (32 ready tasks)";
    sim_spawn("newcomer", newcomer, NULL, 30, DSCHED_FIFO, 0);
    cur_label = "timer_start, earliest of 32";
    (void)dsched_timer_start(timers[FILL], 5000, 0);
    cur_label = "sem_give, wakes 1 of 32 waiters";
    (void)dsched_sem_give(s_wait, NULL);
    cur_label = "sem_take, blocks (32 waiters, 32 timers)";
    (void)dsched_sem_take(s_other, 5000);
    cur_label = "evgrp_set, wakes 32 waiters";
    (void)dsched_evgrp_set(evg, 1u, NULL);
    cur_label = "sleep, 32 timers expire meanwhile";
    dsched_sleep_us(40000);
    step_off();
}

static void chain_measurer(void *x)
{
    (void)x;
    dsched_sleep_us(5000);
    step_on();
    static char name[48];
    snprintf(name, sizeof name, "mutex_lock, chain depth %d", chain_depth);
    cur_label = name;
    (void)dsched_mutex_lock(chain_m[chain_depth], 1000);
    step_off();
}

static void setup(void)
{
    if (chain_depth > 0) {
        for (int i = 0; i <= chain_depth; i++) {
            chain_m[i] = obj(sizeof(dsched_mutex_t));
            dsched_mutex_init(chain_m[i], false);
            sim_spawn("chain", chain_task, (void *)(intptr_t)i, 5, DSCHED_FIFO, 0);
        }
        sim_spawn("measurer", chain_measurer, NULL, 31, DSCHED_FIFO, 0);
        return;
    }
    s_wait = obj(sizeof *s_wait);
    s_other = obj(sizeof *s_other);
    evg = obj(sizeof *evg);
    dsched_sem_init(s_wait, 64, 0);
    dsched_sem_init(s_other, 64, 0);
    dsched_evgrp_init(evg);
    for (int i = 0; i < FILL; i++) {
        sim_spawn("filler", filler, NULL, 10, DSCHED_FIFO, 0);
    }
    for (int i = 0; i < FILL; i++) {
        sim_spawn("waiter", waiter, NULL, 20, DSCHED_FIFO, 0);
        sim_spawn("evwaiter", evwaiter, NULL, 20, DSCHED_FIFO, 0);
    }
    svc = obj(sizeof(dsched_task_t));
    (void)dsched_service_start(svc, obj(SIM_STACK_BYTES), SIM_STACK_BYTES, "svc");
    for (int i = 0; i <= FILL; i++) {
        timers[i] = obj(sizeof(dsched_timer_t));
        dsched_timer_init(timers[i], tcb, NULL);
    }
    sim_spawn("measurer", measurer, NULL, 31, DSCHED_FIFO, 0);
}

static void arm_timers(void *x)
{
    (void)x;
    for (int i = 0; i < FILL; i++) {
        (void)dsched_timer_start(timers[i], 30000u + (unsigned)i * 10u, 0);
    }
}

int main(int argc, char **argv)
{
    chain_depth = argc > 1 ? atoi(argv[1]) : 0;
    stack_t ss = { .ss_sp = malloc(65536), .ss_size = 65536 };
    sigaltstack(&ss, NULL);
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER;
    sigemptyset(&sa.sa_mask);
    sa.sa_sigaction = on_segv;
    sigaction(SIGSEGV, &sa, NULL);
    sa.sa_sigaction = on_trap;
    sigaction(SIGTRAP, &sa, NULL);

    sim_cfg_t c;
    memset(&c, 0, sizeof c);
    c.seed = 1;
    sim_reset(&c);
    tblk_base = sim_task_blocks(&tblk_len);
    setup();
    if (chain_depth == 0) {
        sim_at(1000, 0, arm_timers, NULL);
    }
    sim_run_hook = run_hook;
    sim_stop_t r = sim_run_until(400000);
    step_off();
    finish_section();
    if (r == SIM_STOP_VIOLATION) {
        fprintf(stderr, "violation: %s\n", sim_violation());
        return 1;
    }
    for (unsigned i = 0; i < label_n; i++) {
        label_t *l = &labels[i];
        if (l->sections == 0) {
            continue;
        }
        printf("SECTION %s | %u | %u | %u\n", l->name, l->worst_instr, l->worst_nodes, l->sections);
        printf("RIPS %s |", l->name);
        for (unsigned k = 0; k < l->rip_n; k++) {
            printf(" %lx:%u", (unsigned long)l->rips[k].rip, l->rips[k].n);
        }
        printf("\n");
    }
    return 0;
}
