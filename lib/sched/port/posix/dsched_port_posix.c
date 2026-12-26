/*
 * dsched_port_posix.c — the scheduler core's port for the PC: one host thread per core, real time, real
 * preemption (ADR 086, SPEC-SCHED-01 section 2).
 *
 * How the contract of dsched_port.h is met:
 *   interrupts   SIGUSR1 (directed interrupt, switch request) and SIGUSR2 (the core's timer, a POSIX timer
 *                aimed at the core's thread). "Off" is a blocked signal set, so a request made while masked
 *                stays pending and happens inside the call that unmasks.
 *   a task       runs on a stack the port maps (256 KiB, lazily committed) with a ucontext record at its
 *                top. The stack the caller gives holds only the core's guard words: signal frames of the
 *                host (3.6 KB here, more with AMX) do not fit in an 8 KiB task stack.
 *   the switch   every switch is made in the SIGUSR1/SIGUSR2 handler, which runs on the interrupted task's
 *                own stack. The host kernel has then saved all of that task's registers, vector ones
 *                included, in the handler frame; swapcontext() only saves the few registers C code owns.
 *                The handler leaves for the core's loop (a context of the host thread's own stack), the
 *                loop calls dsched_switch(saved), and swaps to the next task. A task parked in a handler
 *                frame resumes by returning from the handler, on whichever host thread picked it.
 *   storage      nothing of a task lives outside its two stacks, so a deleted task needs no cleanup. The
 *                mapping is keyed by the caller's stack address and reused, or dropped when another stack
 *                overlaps it (its task is gone, or the caller could not have given the memory back).
 *
 * Thread-local addresses are never cached across a switch: a task changes host thread there, so the
 * only reads of thread-local state are in the noipa functions below, and errno is saved and put back.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

#include "duneos/dsched.h"
#include "dsched_posix.h"

#define SIG_SOFT   SIGUSR1
#define SIG_TIMER  SIGUSR2

#define PEND_IPI   1u

#define TASK_STACK_BYTES   (256u * 1024u)
#define GUARD_BYTES        4096u
#define IDLE_STACK_BYTES   4096u
#define MAX_MAPPINGS       8192u

typedef struct port_ctx {
    ucontext_t uc;
    void     (*entry)(void *);
    void      *arg;
} port_ctx_t;

typedef struct pcore {
    pthread_t         th;
    _Atomic uint32_t  pend;
    volatile int      sw;        /* a switch is wanted: made at the end of the handler that sees it */
    volatile int      in_irq;
    volatile int      running;   /* the loop has been entered */
    port_ctx_t       *cur;       /* the context the loop last swapped to */
    port_ctx_t *volatile saved;  /* what the handler left, for dsched_switch() */
    ucontext_t        loop;
    timer_t           timer;
} pcore_t;

typedef struct mapping {
    uintptr_t key;
    size_t    ksize;
    uint8_t  *base;
} mapping_t;

static pcore_t   g_core[DSCHED_NUM_CORES];
static sigset_t  g_irqset;
static mapping_t g_map[MAX_MAPPINGS];
static atomic_flag g_maplock = ATOMIC_FLAG_INIT;
static uint8_t   g_idle_stack[DSCHED_NUM_CORES][IDLE_STACK_BYTES] __attribute__((aligned(DSCHED_STACK_ALIGN)));

static __thread int t_core = -1;

/* --- Thread-local state, one function each, so that no compiler can keep an address across a switch --- */

__attribute__((noipa)) static int core_number(void)
{
    int c = t_core;
    __asm__ volatile("" ::: "memory");
    return c;
}

__attribute__((noipa)) static void core_attach_tls(int c)
{
    t_core = c;
    __asm__ volatile("" ::: "memory");
}

__attribute__((noipa)) static int get_errno(void)
{
    return errno;
}

__attribute__((noipa)) static void set_errno(int e)
{
    errno = e;
}

static pcore_t *this_core(void)
{
    int c = core_number();
    return c < 0 ? NULL : &g_core[c];
}

/* --- Stopping ------------------------------------------------------------------------------------ */

void dsched_port_panic(const char *why)
{
    static const char head[] = "dsched panic: ";
    ssize_t r = write(2, head, sizeof(head) - 1);
    r = write(2, why, strlen(why));
    r = write(2, "\n", 1);
    (void)r;
    abort();
}

void dsched_posix_exit(int code)
{
    dsched_port_irq_off();
    fflush(stdout);
    fflush(stderr);
    _exit(code);
}

int dsched_posix_core(void)
{
    return core_number();
}

/* --- Interrupts ------------------------------------------------------------------------------------ */

dsched_irq_t dsched_port_irq_off(void)
{
    sigset_t old;
    pthread_sigmask(SIG_BLOCK, &g_irqset, &old);
    return (dsched_irq_t)sigismember(&old, SIG_SOFT);
}

void dsched_port_irq_restore(dsched_irq_t state)
{
    if (!state) {
        pthread_sigmask(SIG_UNBLOCK, &g_irqset, NULL);
    }
}

bool dsched_port_in_irq(void)
{
    pcore_t *pc = this_core();
    return pc != NULL && pc->in_irq;
}

/* --- Cores and the lock ----------------------------------------------------------------------------- */

#if DSCHED_NUM_CORES > 1
/* A ticket lock: dsched_port.h requires a fair lock. */
static atomic_uint g_ticket;
static atomic_uint g_serving;
static _Atomic int g_owner = -1;

unsigned dsched_port_core_id(void)
{
    int c = core_number();
    if (c < 0) {
        dsched_port_panic("core id asked outside a core thread");
    }
    return (unsigned)c;
}

void dsched_port_lock(void)
{
    int me = core_number();
    if (atomic_load_explicit(&g_owner, memory_order_relaxed) == me) {
        dsched_port_panic("scheduler lock taken twice by one core");
    }
    unsigned mine = atomic_fetch_add_explicit(&g_ticket, 1u, memory_order_relaxed);
    unsigned spins = 0;
    while (atomic_load_explicit(&g_serving, memory_order_acquire) != mine) {
        if (++spins >= 64u) {
            sched_yield();
            spins = 0;
        }
    }
    atomic_store_explicit(&g_owner, me, memory_order_relaxed);
}

void dsched_port_unlock(void)
{
    if (atomic_load_explicit(&g_owner, memory_order_relaxed) != core_number()) {
        dsched_port_panic("scheduler lock released by a core that does not hold it");
    }
    atomic_store_explicit(&g_owner, -1, memory_order_relaxed);
    atomic_store_explicit(&g_serving, atomic_load_explicit(&g_serving, memory_order_relaxed) + 1u, memory_order_release);
}

void dsched_port_ipi(unsigned core)
{
    pcore_t *pc = &g_core[core];
    atomic_fetch_or_explicit(&pc->pend, PEND_IPI, memory_order_release);
    pthread_kill(pc->th, SIG_SOFT);
}
#endif

/* --- Time -------------------------------------------------------------------------------------------- */

static _Atomic uint64_t g_clock_offset_us;

static _Atomic uint64_t g_epoch_us;

static uint64_t host_raw_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

/* The clock starts near zero, as the chip's does, so that a test can set it close to 2^32. */
static uint64_t host_epoch_us(void)
{
    uint64_t e = atomic_load_explicit(&g_epoch_us, memory_order_relaxed);
    if (e == 0u) {
        uint64_t zero = 0u;
        atomic_compare_exchange_strong(&g_epoch_us, &zero, host_raw_us());
        e = atomic_load_explicit(&g_epoch_us, memory_order_relaxed);
    }
    return e;
}

static uint64_t host_us(void)
{
    uint64_t epoch = host_epoch_us();
    return host_raw_us() - epoch;
}

uint64_t dsched_port_now_us(void)
{
    return host_us() + atomic_load_explicit(&g_clock_offset_us, memory_order_relaxed);
}

void dsched_posix_set_clock(uint64_t now_us)
{
    uint64_t host = host_us();
    uint64_t old = atomic_load_explicit(&g_clock_offset_us, memory_order_relaxed);
    if (now_us < host + old) {
        dsched_port_panic("the clock was set back");
    }
    atomic_store_explicit(&g_clock_offset_us, now_us - host, memory_order_relaxed);
}

void dsched_port_timer_arm(uint64_t deadline_us)
{
    pcore_t *pc = this_core();
    struct itimerspec its;
    memset(&its, 0, sizeof(its));
    uint64_t off = atomic_load_explicit(&g_clock_offset_us, memory_order_relaxed);
    uint64_t host_deadline = deadline_us > off ? deadline_us - off : 0u;
    if (deadline_us != UINT64_MAX && host_deadline <= (uint64_t)INT64_MAX / 1000u / 2u) {
        uint64_t ns = (host_deadline + host_epoch_us()) * 1000u;
        its.it_value.tv_sec = (time_t)(ns / 1000000000u);
        its.it_value.tv_nsec = (long)(ns % 1000000000u);
        if (its.it_value.tv_sec == 0 && its.it_value.tv_nsec == 0) {
            its.it_value.tv_nsec = 1;
        }
    }
    timer_settime(pc->timer, TIMER_ABSTIME, &its, NULL);
}

/* --- Task stacks and first contexts ------------------------------------------------------------------ */

static void map_lock(sigset_t *old)
{
    pthread_sigmask(SIG_BLOCK, &g_irqset, old);
    while (atomic_flag_test_and_set_explicit(&g_maplock, memory_order_acquire)) {
        sched_yield();
    }
}

static void map_unlock(const sigset_t *old)
{
    atomic_flag_clear_explicit(&g_maplock, memory_order_release);
    pthread_sigmask(SIG_SETMASK, old, NULL);
}

static uint8_t *mapping_for(void *stack, uint32_t size)
{
    uintptr_t key = (uintptr_t)stack;
    uint8_t *found = NULL;
    mapping_t *freeslot = NULL;
    sigset_t old;
    map_lock(&old);
    for (unsigned i = 0; i < MAX_MAPPINGS; i++) {
        mapping_t *m = &g_map[i];
        if (m->base == NULL) {
            if (freeslot == NULL) {
                freeslot = m;
            }
        } else if (m->key == key && m->ksize == size) {
            found = m->base;
        } else if (m->key < key + size && key < m->key + m->ksize) {
            munmap(m->base, TASK_STACK_BYTES + GUARD_BYTES);
            m->base = NULL;
            if (freeslot == NULL) {
                freeslot = m;
            }
        }
    }
    if (found == NULL) {
        if (freeslot == NULL) {
            map_unlock(&old);
            dsched_port_panic("too many task stacks for the PC port");
        }
        void *p = mmap(NULL, TASK_STACK_BYTES + GUARD_BYTES, PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_STACK, -1, 0);
        if (p == MAP_FAILED) {
            map_unlock(&old);
            dsched_port_panic("mmap of a task stack failed");
        }
        mprotect(p, GUARD_BYTES, PROT_NONE);
        freeslot->key = key;
        freeslot->ksize = size;
        freeslot->base = p;
        found = p;
    }
    map_unlock(&old);
    return found;
}

static void task_trampoline(void)
{
    pcore_t *pc = this_core();
    port_ctx_t *r = pc->cur;
    pc->in_irq = 0;
    pthread_sigmask(SIG_UNBLOCK, &g_irqset, NULL);
    r->entry(r->arg);
    dsched_task_exit();
}

void *dsched_port_ctx_init(void *stack, uint32_t size, void (*entry)(void *), void *arg)
{
    uint8_t *base = mapping_for(stack, size);
    uintptr_t top = ((uintptr_t)base + GUARD_BYTES + TASK_STACK_BYTES - sizeof(port_ctx_t)) & ~(uintptr_t)63u;
    port_ctx_t *r = (port_ctx_t *)top;
    memset(r, 0, sizeof(*r));
    getcontext(&r->uc);
    r->entry = entry;
    r->arg = arg;
    r->uc.uc_stack.ss_sp = base + GUARD_BYTES;
    r->uc.uc_stack.ss_size = (size_t)(top - (uintptr_t)(base + GUARD_BYTES));
    r->uc.uc_link = NULL;
    r->uc.uc_sigmask = g_irqset;
    makecontext(&r->uc, task_trampoline, 0);
    return r;
}

/* --- The switch ---------------------------------------------------------------------------------------- */

/* The core's loop: off every task's stack, on the host thread's own. */
static void core_loop(pcore_t *pc, void *saved) __attribute__((noreturn));
static void core_loop(pcore_t *pc, void *saved)
{
    for (;;) {
        port_ctx_t *next = dsched_switch(saved);
        pc->cur = next;
        pc->saved = NULL;
        if (pc->sw) {
            pc->sw = 0;
            pthread_kill(pthread_self(), SIG_SOFT);
        }
        swapcontext(&pc->loop, &next->uc);
        saved = pc->saved;
    }
}

void dsched_port_switch_request(void)
{
    pcore_t *pc = this_core();
    if (!pc->running) {
        pc->running = 1;
        pc->in_irq = 1;
        core_loop(pc, NULL);
    }
    pc->sw = 1;
    if (!pc->in_irq) {
        pthread_kill(pthread_self(), SIG_SOFT);
    }
}

static void irq_handler(int sig, siginfo_t *si, void *uc)
{
    (void)si;
    (void)uc;
    int e = get_errno();
    pcore_t *pc = this_core();
    pc->in_irq = 1;
    if (sig == SIG_TIMER) {
        dsched_on_timer();
    } else {
#if DSCHED_NUM_CORES > 1
        if (atomic_exchange_explicit(&pc->pend, 0, memory_order_acquire) & PEND_IPI) {
            dsched_on_ipi();
        }
#endif
    }
    if (pc->sw) {
        pc->sw = 0;
        port_ctx_t *me = pc->cur;
        pc->saved = me;
        swapcontext(&me->uc, &pc->loop);
        pc = this_core();
    }
    pc->in_irq = 0;
    set_errno(e);
}

void dsched_port_idle_wait(void)
{
    sigset_t wait;
    pthread_sigmask(SIG_BLOCK, NULL, &wait);
    sigdelset(&wait, SIG_SOFT);
    sigdelset(&wait, SIG_TIMER);
    sigsuspend(&wait);
}

/* --- Running the core on the PC --------------------------------------------------------------------------- */

static void core_attach(unsigned c)
{
    core_attach_tls((int)c);
    pcore_t *pc = &g_core[c];
    pc->th = pthread_self();
    pthread_sigmask(SIG_BLOCK, &g_irqset, NULL);
    struct sigevent sev;
    memset(&sev, 0, sizeof(sev));
    sev.sigev_notify = SIGEV_THREAD_ID;
    sev.sigev_signo = SIG_TIMER;
    sev._sigev_un._tid = (pid_t)syscall(SYS_gettid);
    if (timer_create(CLOCK_MONOTONIC, &sev, &pc->timer) != 0) {
        dsched_port_panic("timer_create failed");
    }
}

#if DSCHED_NUM_CORES > 1
static void *core_thread(void *arg)
{
    unsigned c = (unsigned)(uintptr_t)arg;
    core_attach(c);
    dsched_start(g_idle_stack[c], IDLE_STACK_BYTES);
    return NULL;
}
#endif

void dsched_posix_run(const dsched_hooks_t *hooks, void (*setup)(void *arg), void *arg)
{
    sigemptyset(&g_irqset);
    sigaddset(&g_irqset, SIG_SOFT);
    sigaddset(&g_irqset, SIG_TIMER);

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = irq_handler;
    sa.sa_flags = SA_SIGINFO | SA_RESTART;
    sa.sa_mask = g_irqset;
    sigaction(SIG_SOFT, &sa, NULL);
    sigaction(SIG_TIMER, &sa, NULL);

    (void)host_epoch_us();
    core_attach(0);
    dsched_init(hooks);
    if (setup != NULL) {
        setup(arg);
    }
#if DSCHED_NUM_CORES > 1
    for (unsigned c = 1; c < DSCHED_NUM_CORES; c++) {
        pthread_t th;
        if (pthread_create(&th, NULL, core_thread, (void *)(uintptr_t)c) != 0) {
            dsched_port_panic("pthread_create failed");
        }
    }
#endif
    dsched_start(g_idle_stack[0], IDLE_STACK_BYTES);
    dsched_port_panic("dsched_start returned");
}
