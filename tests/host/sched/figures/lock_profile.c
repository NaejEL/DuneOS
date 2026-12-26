/*
 * lock_profile.c — AC22: the longest locked section of each call, with 32 ready tasks, 32 timers and 32
 * waiters. x86-64 Linux only.
 *
 * The simulator runs the real core. The process single-steps itself (trap flag); each step taken while the
 * running activity holds the scheduler lock is one instruction of a locked section, and its address goes into
 * a histogram. Task blocks and scenario objects sit on pages of their own; they are kept PROT_NONE and every
 * touch inside a section is counted when it is not on the page of the previous touch: the number of node VISITS
 * of the section (a node walked twice counts twice, which is what a bound on the time of the hold must count). The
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
#define MAX_LABELS 120
#define MAX_RIPS 4096

static _Alignas(4096) uint8_t arena[400u * 4096u];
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
    char     name[96];
    unsigned worst_instr;
    unsigned worst_nodes;
    unsigned sections;
    unsigned long total_instr;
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
static uintptr_t last_page;
static uintptr_t reprotect;
static void *tblk_base;
static size_t tblk_len;
static volatile bool measuring;

extern const char *volatile handler_name;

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
    l->total_instr += sec_instr;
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
        if (page != last_page) {
            last_page = page;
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
            last_page = 0;
            sec_label = label_of(dsched_port_in_irq() ? handler_name : (const char *)cur_label);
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

enum { M_BASE, M_CHAIN, M_EVDEINIT, M_MUTEX, M_QUEUE, M_DEMOTED, M_REAP };
static int mode = M_BASE;

static dsched_sem_t *s_wait, *s_other, *s_ping;
static dsched_timer_t *timers[FILL + 1];
static dsched_evgrp_t *evg;
static dsched_mutex_t *mx_big;
static dsched_queue_t *q_recv, *q_send;
static dsched_task_t *svc;
static dsched_task_t *fillers[FILL];
static dsched_mutex_t *chain_m[20];
static int chain_depth;

#define QITEM DSCHED_QUEUE_ITEM_MAX

/* A label is entered when it is set, so that a call that takes no lock shows up with no section. */
static void measure(const char *l)
{
    (void)label_of(l);
    cur_label = l;
}

static void filler(void *x) { (void)x; sim_work(100000000u); }
static void waiter(void *x) { (void)x; (void)dsched_sem_take(s_wait, DSCHED_FOREVER); sim_work(100000000u); }
static void evwaiter(void *x) { (void)x; (void)dsched_evgrp_wait(evg, 1u, false, false, DSCHED_FOREVER, NULL); sim_work(100000000u); }
static void mxwaiter(void *x) { (void)x; (void)dsched_mutex_lock(mx_big, DSCHED_FOREVER); sim_work(100000000u); }
static void pinger(void *x) { (void)x; for (;;) { (void)dsched_sem_take(s_ping, DSCHED_FOREVER); } }
static void qreceiver(void *x) { (void)x; uint8_t b[QITEM]; (void)dsched_queue_receive(q_recv, b, DSCHED_FOREVER); sim_work(100000000u); }
static void qsender(void *x) { (void)x; uint8_t b[QITEM]; memset(b, 7, sizeof b); (void)dsched_queue_send(q_send, b, false, DSCHED_FOREVER, NULL); sim_work(100000000u); }
static void hard_spinner(void *x) { (void)x; sim_work(100000000u); }
static void tcb(void *x) { (void)x; }
static void newcomer(void *x) { (void)x; }
static void ender(void *x) { (void)x; }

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

static void measurer_base(void *x)
{
    (void)x;
    dsched_sleep_us(2000);
    step_on();

    measure("task_init (32 ready tasks)");
    sim_spawn("newcomer", newcomer, NULL, 30, DSCHED_FIFO, 0);
    measure("timer_start, earliest of 32");
    (void)dsched_timer_start(timers[FILL], 5000, 0);
    measure("timer_stop");
    (void)dsched_timer_stop(timers[FILL]);
    measure("timer_active");
    (void)dsched_timer_active(timers[3]);
    measure("sem_give, wakes 1 of 32 waiters");
    (void)dsched_sem_give(s_wait, NULL);
    measure("sem_give, no waiter");
    (void)dsched_sem_give(s_other, NULL);
    measure("sem_take, immediate");
    (void)dsched_sem_take(s_other, 0);
    measure("sem_take, blocks (32 waiters, 32 timers)");
    (void)dsched_sem_take(s_other, 5000);
    measure("sem_deinit");
    dsched_sem_deinit(s_other);
    measure("sem_give, wakes a task of the other core");
    (void)dsched_sem_give(s_ping, NULL);
    measure("mutex_lock, free");
    (void)dsched_mutex_lock(chain_m[0], 0);
    measure("mutex_unlock, no waiter");
    (void)dsched_mutex_unlock(chain_m[0]);
    measure("mutex_deinit");
    dsched_mutex_deinit(chain_m[0]);
    measure("evgrp_wait, blocks (32 waiters)");
    (void)dsched_evgrp_wait(evg, 2u, false, false, 3000, NULL);
    measure("evgrp_get");
    (void)dsched_evgrp_get(evg);
    measure("evgrp_clear");
    (void)dsched_evgrp_clear(evg, 2u);
    measure("evgrp_set, wakes 32 waiters");
    (void)dsched_evgrp_set(evg, 1u, NULL);
    measure("evgrp_wait, satisfied");
    (void)dsched_evgrp_wait(evg, 1u, true, false, 0, NULL);
    measure("yield");
    dsched_yield();
    measure("task_suspend, a ready task");
    (void)dsched_task_suspend(fillers[0]);
    measure("task_resume");
    dsched_task_resume(fillers[0]);
    measure("task_delete, a ready task");
    (void)dsched_task_delete(fillers[1]);
    measure("task_wait_dead, a task that is gone");
    dsched_task_wait_dead(fillers[1]);
    measure("task_consumed_us");
    (void)dsched_task_consumed_us(fillers[2]);
    measure("core_idle_us");
    (void)dsched_core_idle_us(1);
    measure("task_overruns");
    (void)dsched_task_overruns(fillers[2]);
    measure("stats");
    (void)dsched_stats();
    measure("now_us");
    (void)dsched_now_us();
    measure("current");
    (void)dsched_current();
    measure("task_stack_free");
    (void)dsched_task_stack_free(fillers[2]);
    measure("sleep_until, 32 timers expire meanwhile");
    dsched_sleep_until_us(dsched_now_us() + 20000);
    measure("sleep, 32 timers expire meanwhile");
    dsched_sleep_us(20000);
    measure("task_exit");
    dsched_task_exit();
}

static void measurer_evdeinit(void *x)
{
    (void)x;
    dsched_sleep_us(2000);
    step_on();
    measure("evgrp_deinit, 32 waiters");
    dsched_evgrp_deinit(evg);
    measure("(woken waiters run)");
    dsched_sleep_us(2000);
    step_off();
}

static void measurer_mutex(void *x)
{
    (void)x;
    (void)dsched_mutex_lock(mx_big, 0);
    dsched_sleep_us(2000);
    step_on();
    measure("mutex_unlock, 32 waiters");
    (void)dsched_mutex_unlock(mx_big);
    measure("(woken waiters run)");
    dsched_sleep_us(2000);
    step_off();
}

static void measurer_queue(void *x)
{
    (void)x;
    uint8_t b[QITEM];
    memset(b, 3, sizeof b);
    dsched_sleep_us(2000);
    step_on();
    measure("queue_send, largest item, wakes a receiver");
    (void)dsched_queue_send(q_recv, b, false, 0, NULL);
    measure("queue_receive, largest item, wakes a sender");
    (void)dsched_queue_receive(q_send, b, 0);
    measure("queue_send, largest item, to the front");
    (void)dsched_queue_send(q_send, b, true, 0, NULL);
    measure("queue_send, largest item, queue full");
    (void)dsched_queue_send(q_send, b, false, 0, NULL);
    measure("queue_receive, largest item, immediate");
    (void)dsched_queue_receive(q_send, b, 0);
    measure("queue_receive, largest item, empty");
    (void)dsched_queue_receive(q_send, b, 0);
    measure("queue_deinit");
    dsched_queue_deinit(q_send);
    step_off();
}

static void measurer_demoted(void *x)
{
    (void)x;
    dsched_sleep_us(2000);
    step_on();
    measure("(timer interrupts of 32 demoted tasks)");
    dsched_sleep_us(120000);
    step_off();
}

static void measurer_reap(void *x)
{
    (void)x;
    dsched_sleep_us(2000);
    step_on();
    measure("reap_one");
    (void)dsched_reap_one();
    measure("reap_one, none to reap");
    (void)dsched_reap_one();
    step_off();
}

static void chain_measurer(void *x)
{
    (void)x;
    dsched_sleep_us(5000);
    step_on();
    static char name[48];
    snprintf(name, sizeof name, "mutex_lock, chain depth %d", chain_depth);
    measure(name);
    (void)dsched_mutex_lock(chain_m[chain_depth], 1000);
    step_off();
}

static void setup(void)
{
    if (mode == M_CHAIN) {
        for (int i = 0; i <= chain_depth; i++) {
            chain_m[i] = obj(sizeof(dsched_mutex_t));
            dsched_mutex_init(chain_m[i], false);
            sim_spawn("chain", chain_task, (void *)(intptr_t)i, 5, DSCHED_FIFO, 0);
        }
        sim_spawn("measurer", chain_measurer, NULL, 31, DSCHED_FIFO, 0);
        return;
    }
    if (mode != M_REAP) {
        svc = obj(sizeof(dsched_task_t));
        (void)dsched_service_start(svc, obj(SIM_STACK_BYTES), SIM_STACK_BYTES, "svc");
    }
    if (mode == M_EVDEINIT) {
        evg = obj(sizeof *evg);
        dsched_evgrp_init(evg);
        for (int i = 0; i < FILL; i++) {
            sim_spawn("evwaiter", evwaiter, NULL, (uint8_t)(10 + i % 7), DSCHED_FIFO, 0);
        }
        sim_spawn("measurer", measurer_evdeinit, NULL, 31, DSCHED_FIFO, 0);
        return;
    }
    if (mode == M_MUTEX) {
        mx_big = obj(sizeof *mx_big);
        dsched_mutex_init(mx_big, false);
        for (int i = 0; i < FILL; i++) {
            sim_spawn("mxwaiter", mxwaiter, NULL, (uint8_t)(6 + i % 9), DSCHED_FIFO, 0);
        }
        sim_spawn("owner", measurer_mutex, NULL, 31, DSCHED_FIFO, 0);
        return;
    }
    if (mode == M_QUEUE) {
        q_recv = obj(sizeof *q_recv);
        q_send = obj(sizeof *q_send);
        (void)dsched_queue_init(q_recv, obj(2u * QITEM), QITEM, 2);
        (void)dsched_queue_init(q_send, obj(2u * QITEM), QITEM, 1);
        uint8_t full[QITEM];
        memset(full, 1, sizeof full);
        (void)dsched_queue_send(q_send, full, false, 0, NULL);
        for (int i = 0; i < FILL; i++) {
            sim_spawn("filler", filler, NULL, 10, DSCHED_FIFO, 0);
        }
        sim_spawn("qreceiver", qreceiver, NULL, 20, DSCHED_FIFO, 0);
        sim_spawn("qsender", qsender, NULL, 20, DSCHED_FIFO, 0);
        sim_spawn("measurer", measurer_queue, NULL, 31, DSCHED_FIFO, 0);
        return;
    }
    if (mode == M_DEMOTED) {
        for (int i = 0; i < FILL; i++) {
            dsched_task_cfg_t c;
            memset(&c, 0, sizeof c);
            c.name = "hard";
            c.entry = hard_spinner;
            c.level = (uint8_t)(DSCHED_LEVEL_HARD_MIN + i % 5);
            c.policy = DSCHED_FIFO;
            c.core = 0;
            c.budget_us = 100;
            c.period_us = 50000u + (uint32_t)i * 700u;
            if (sim_spawn_cfg(&c) == NULL) {
                fprintf(stderr, "lock_profile: a hard task was refused\n");
                exit(2);
            }
        }
        sim_spawn("measurer", measurer_demoted, NULL, 31, DSCHED_FIFO, 0);
        return;
    }
    if (mode == M_REAP) {
        for (int i = 0; i < 4; i++) {
            sim_spawn("ender", ender, NULL, 20, DSCHED_FIFO, 0);
        }
        sim_spawn("measurer", measurer_reap, NULL, 31, DSCHED_FIFO, 0);
        return;
    }
    s_wait = obj(sizeof *s_wait);
    s_other = obj(sizeof *s_other);
    s_ping = obj(sizeof *s_ping);
    evg = obj(sizeof *evg);
    chain_m[0] = obj(sizeof(dsched_mutex_t));
    dsched_sem_init(s_wait, 64, 0);
    dsched_sem_init(s_other, 64, 0);
    dsched_sem_init(s_ping, 64, 0);
    dsched_mutex_init(chain_m[0], false);
    dsched_evgrp_init(evg);
    for (int i = 0; i < FILL; i++) {
        fillers[i] = sim_spawn("filler", filler, NULL, 10, DSCHED_FIFO, 0);
    }
    for (int i = 0; i < FILL; i++) {
        sim_spawn("waiter", waiter, NULL, 20, DSCHED_FIFO, 0);
        sim_spawn("evwaiter", evwaiter, NULL, 20, DSCHED_FIFO, 0);
    }
    sim_spawn("pinger", pinger, NULL, 20, DSCHED_FIFO, 1);
    for (int i = 0; i <= FILL; i++) {
        timers[i] = obj(sizeof(dsched_timer_t));
        dsched_timer_init(timers[i], tcb, NULL);
    }
    sim_spawn("measurer", measurer_base, NULL, 31, DSCHED_FIFO, 0);
}

static void arm_timers(void *x)
{
    (void)x;
    for (int i = 0; i < FILL; i++) {
        (void)dsched_timer_start(timers[i], 30000u + (unsigned)i * 10u, 0);
    }
}

/* Each interrupt entry is run through a wrapper (the link has --wrap) that names it for the sections it holds. */
const char *volatile handler_name = "(interrupt)";
void __real_dsched_on_timer(void);
void __real_dsched_on_ipi(void);
void *__real_dsched_switch(void *saved);
void __wrap_dsched_on_timer(void) { handler_name = "on_timer"; __real_dsched_on_timer(); }
void __wrap_dsched_on_ipi(void) { handler_name = "on_ipi"; __real_dsched_on_ipi(); }
void *__wrap_dsched_switch(void *saved) { handler_name = "switch"; return __real_dsched_switch(saved); }

int main(int argc, char **argv)
{
    const char *m = argc > 1 ? argv[1] : "base";
    if (strncmp(m, "chain:", 6) == 0) {
        mode = M_CHAIN;
        chain_depth = atoi(m + 6);
    } else if (strcmp(m, "evdeinit") == 0) {
        mode = M_EVDEINIT;
    } else if (strcmp(m, "mutex") == 0) {
        mode = M_MUTEX;
    } else if (strcmp(m, "queue") == 0) {
        mode = M_QUEUE;
    } else if (strcmp(m, "demoted") == 0) {
        mode = M_DEMOTED;
    } else if (strcmp(m, "reap") == 0) {
        mode = M_REAP;
    }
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
    if (mode == M_BASE) {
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
        printf("SECTION %s | %u | %u | %u | %lu\n", l->name, l->worst_instr, l->worst_nodes, l->sections, l->total_instr);
        printf("RIPS %s |", l->name);
        for (unsigned k = 0; k < l->rip_n; k++) {
            printf(" %lx:%u", (unsigned long)l->rips[k].rip, l->rips[k].n);
        }
        printf("\n");
    }
    return 0;
}
