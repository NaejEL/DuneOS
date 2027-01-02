/*
 * dsched_port_xtensa.c — the Xtensa half of the scheduler port (dsched_port.h, ADR 089): the first context, the switch
 * request, the interrupt dispatch, the wait for interrupt, the core's set-up. The vectors and the switch itself are in
 * dsched_vectors_xtensa.S.
 */
#include <stddef.h>

#include "duneos/dsched.h"
#include "dsched_xtensa.h"

#define IRAM __attribute__((section(".iram1.dsched")))

#define PS_TASK 0x40030u   /* windows on, UM, EXCM: what rfe turns into a task with interrupts on */
#define SWITCH_BIT (1u << DSCHED_XT_INT_SWITCH)

_Static_assert(offsetof(dsched_xtensa_cpu_t, limit) == DSCHED_XT_C_LIMIT, "cpu layout");
_Static_assert(offsetof(dsched_xtensa_cpu_t, irq_sp) == DSCHED_XT_C_IRQ_SP, "cpu layout");
_Static_assert(offsetof(dsched_xtensa_cpu_t, irq_top) == DSCHED_XT_C_IRQ_TOP, "cpu layout");
_Static_assert(offsetof(dsched_xtensa_cpu_t, fatal_sp) == DSCHED_XT_C_FATAL_SP, "cpu layout");
_Static_assert(offsetof(dsched_xtensa_cpu_t, stamp) == DSCHED_XT_C_STAMP, "cpu layout");
#ifndef DSCHED_XTENSA_CHAIN
_Static_assert(offsetof(dsched_xtensa_cpu_t, fault) == DSCHED_XT_C_FAULT, "cpu layout");
_Static_assert(offsetof(dsched_xtensa_fault_t, a0) == DSCHED_XT_X_A0, "fault layout");
_Static_assert(offsetof(dsched_xtensa_fault_t, ar) == DSCHED_XT_X_AR, "fault layout");
#endif
_Static_assert(DSCHED_XT_FRAME + 16u == DSCHED_PORT_CTX_BYTES, "frame size");

#define RSR(name) ({ uint32_t v_; __asm__ volatile("rsr." #name " %0" : "=a"(v_)); v_; })
#define WSR(name, v) __asm__ volatile("wsr." #name " %0" : : "a"((uint32_t)(v)) : "memory")

static dsched_xtensa_cpu_t g_cpu[DSCHED_NUM_CORES] __attribute__((aligned(16)));
#ifndef DSCHED_XTENSA_CHAIN
static dsched_xtensa_handler_t g_handler[32];
#define dsched_xtensa_line(line) g_handler[line]()
#endif

void dsched_xtensa_enter(dsched_xtensa_cpu_t *cpu, void *frame, volatile unsigned *left) __attribute__((noreturn));
void dsched_xtensa_task_start(void);
bool dsched_xtensa_dispatch(void);

/* The lowest address a task may use: above the core's guard words and one aligned watched zone. */
static uint32_t stack_limit(uintptr_t stack)
{
    uintptr_t zone = (stack + DSCHED_STACK_GUARD_BYTES + DSCHED_XT_GUARD - 1u) & ~(uintptr_t)(DSCHED_XT_GUARD - 1u);
    return (uint32_t)(zone + DSCHED_XT_GUARD);
}

IRAM void *dsched_port_ctx_init(void *stack, uint32_t size, void (*entry)(void *), void *arg)
{
    uintptr_t top = ((uintptr_t)stack + size) & ~(uintptr_t)15u;
    uint32_t threadptr = 0u;
#ifdef DSCHED_XTENSA_CHAIN
    top = dsched_xtensa_tls(top, &threadptr);
#endif
    uint32_t *f = (uint32_t *)(top - DSCHED_PORT_CTX_BYTES);
    for (unsigned i = 0; i < DSCHED_PORT_CTX_BYTES / 4u; i++) {
        f[i] = 0u;
    }
    f[DSCHED_XT_F_A(1) / 4] = (uint32_t)top;
    f[DSCHED_XT_F_A(2) / 4] = (uint32_t)(uintptr_t)entry;
    f[DSCHED_XT_F_A(3) / 4] = (uint32_t)(uintptr_t)arg;
    f[DSCHED_XT_F_PC / 4] = (uint32_t)(uintptr_t)&dsched_xtensa_task_start;
    f[DSCHED_XT_F_PS / 4] = PS_TASK;
    f[DSCHED_XT_F_THREADPTR / 4] = threadptr;
    f[DSCHED_XT_F_LIMIT / 4] = stack_limit((uintptr_t)stack);
    return f;
}

IRAM void dsched_port_switch_request(void)
{
    dsched_irq_t s = dsched_port_irq_off();
    dsched_xtensa_cpu_t *cpu = &g_cpu[dsched_port_core_id()];
    if (cpu->first == 0u) {
        __asm__ volatile("wsr.intset %0\n\trsync" : : "a"(SWITCH_BIT) : "memory");
    } else if (!dsched_port_in_irq()) {
        cpu->first = 0u;
        void *frame = dsched_switch(NULL);
        /* From here on handlers start at the top of the stack this code runs on: it never returns. */
        cpu->irq_sp = cpu->irq_top;
#ifdef DSCHED_XTENSA_CHAIN
        dsched_xtensa_enter(cpu, frame, &port_uxCoreStartupDone[dsched_port_core_id()]);
#else
        dsched_xtensa_enter(cpu, frame, NULL);
#endif
    }
    dsched_port_irq_restore(s);
}

#ifdef DSCHED_XTENSA_CHAIN
/* Runs `fn` inside this handler with every interrupt on, and no switch until it returns. The interrupted task cannot
 * tell: `fn` has the interrupt stack, and a handler that cuts into it runs below it on the same stack. */
IRAM static void run_open(dsched_xtensa_cpu_t *cpu, void (*fn)(void))
{
    const uint32_t ps = RSR(ps);
    const uint32_t sp = cpu->irq_sp;
    const uint32_t limit = cpu->limit;
    cpu->parked = 1u;
    cpu->held++;
    cpu->irq_sp = 0u;
    cpu->limit = RSR(dbreaka1) + DSCHED_XT_GUARD;
    __asm__ volatile("wsr.ps %0\n\trsync" : : "a"((ps & ~0xFu) | 0x20u) : "memory");
    fn();
    __asm__ volatile("rsil a2, 3\n\twsr.ps %0\n\trsync" : : "a"(ps) : "a2", "memory");
    cpu->limit = limit;
    cpu->irq_sp = sp;
    cpu->held--;
    cpu->parked = 0u;
    if (cpu->held == 0u && cpu->held_switch != 0u) {
        cpu->held_switch = 0u;
        WSR(intset, SWITCH_BIT);
        __asm__ volatile("rsync");
    }
}
#endif

/* Runs the handler of every pending line; true when a switch was among them. */
IRAM bool dsched_xtensa_dispatch(void)
{
    bool wanted = false;
    for (;;) {
        uint32_t pending = RSR(interrupt) & RSR(intenable) & DSCHED_XT_LEVEL1_MASK;
        if (pending == 0u) {
#ifdef DSCHED_XTENSA_CHAIN
            dsched_xtensa_cpu_t *cpu = &g_cpu[dsched_port_core_id()];
            if (cpu->parked == 0u && dsched_xtensa_park_asked()) {
                run_open(cpu, dsched_xtensa_park);
                continue;
            }
            if (wanted && cpu->held != 0u) {
                cpu->held_switch = 1u;
                return false;
            }
            if (wanted) {
                dsched_xtensa_check_switch();
            }
#endif
            return wanted;
        }
        if (pending & SWITCH_BIT) {
            WSR(intclear, SWITCH_BIT);
            __asm__ volatile("rsync");
            wanted = true;
            pending &= ~SWITCH_BIT;
        }
        while (pending != 0u) {
            unsigned line = 31u - (unsigned)__builtin_clz(pending);
            pending &= ~(1u << line);
            dsched_xtensa_line(line);
        }
    }
}

#ifdef DSCHED_XTENSA_CHAIN
IRAM void dsched_xtensa_hold(void)
{
    dsched_irq_t s = dsched_port_irq_off();
    g_cpu[dsched_port_core_id()].held++;
    dsched_port_irq_restore(s);
}

IRAM void dsched_xtensa_release(void)
{
    dsched_irq_t s = dsched_port_irq_off();
    dsched_xtensa_cpu_t *cpu = &g_cpu[dsched_port_core_id()];
    if (--cpu->held == 0u && cpu->held_switch != 0u) {
        cpu->held_switch = 0u;
        __asm__ volatile("wsr.intset %0\n\trsync" : : "a"(SWITCH_BIT) : "memory");
    }
    dsched_port_irq_restore(s);
}

uint32_t dsched_xtensa_holds(unsigned core)
{
    return g_cpu[core].held;
}

IRAM bool dsched_xtensa_is_held(void)
{
    dsched_irq_t s = dsched_port_irq_off();
    bool held = g_cpu[dsched_port_core_id()].held != 0u;
    dsched_port_irq_restore(s);
    return held;
}
#else
IRAM void dsched_port_idle_wait(void)
{
    /* The handler runs inside the wait: WAITI lowers the level and sleeps in one step. */
    __asm__ volatile("memw\n\twaiti 0\n\trsil a2, 3" : : : "a2", "memory");
}

__attribute__((weak)) void dsched_xtensa_report(const char *why)
{
    (void)why;
}

void dsched_port_panic(const char *why)
{
    (void)dsched_port_irq_off();
    dsched_xtensa_report(why);
    for (;;) {
        __asm__ volatile("waiti 3");
    }
}

void dsched_xtensa_irq_handler(unsigned line, dsched_xtensa_handler_t fn)
{
    g_handler[line] = fn;
}
#endif

void dsched_xtensa_irq_enable(unsigned line)
{
    dsched_irq_t s = dsched_port_irq_off();
    WSR(intenable, RSR(intenable) | (1u << line));
    dsched_port_irq_restore(s);
}

void dsched_xtensa_core_init(unsigned core, uint32_t irq_stack_bottom, uint32_t irq_stack_top, uint32_t fatal_sp)
{
    dsched_xtensa_cpu_t *cpu = &g_cpu[core];
    cpu->limit = 0u;
    cpu->irq_sp = 0u;
    cpu->irq_top = irq_stack_top;
    cpu->fatal_sp = fatal_sp;
    cpu->first = 1u;
    WSR(misc0, (uintptr_t)cpu);
    WSR(vecbase, (uintptr_t)dsched_xtensa_vectors);
    WSR(cpenable, 0u);
#ifndef DSCHED_XTENSA_CHAIN
    /* S32C1I becomes one bus transaction for every kind of memory, as the ROM sets it: the atomics need it. */
    WSR(atomctl, 0x15u);
    WSR(intenable, 0u);
    WSR(intclear, 0xFFFFFFFFu);
#endif
    /* Watchpoint 0 is the running task's: off until the first one. */
    WSR(dbreakc0, 0u);
    WSR(dbreaka1, (irq_stack_bottom + DSCHED_XT_GUARD - 1u) & ~(DSCHED_XT_GUARD - 1u));
    WSR(dbreakc1, 0x80000000u);
    __asm__ volatile("isync");
    dsched_xtensa_irq_enable(DSCHED_XT_INT_SWITCH);
}

void dsched_xtensa_describe(unsigned core, void (*print)(const char *fmt, ...))
{
    print("core %u: PRID %08x PS %08x VECBASE %08x INTENABLE %08x CPENABLE %x\r\n", core, (unsigned)RSR(prid),
          (unsigned)RSR(ps), (unsigned)RSR(vecbase), (unsigned)RSR(intenable), (unsigned)RSR(cpenable));
    print("core %u: DBREAKA1 %08x DBREAKC1 %08x ATOMCTL %08x WINDOWSTART %04x\r\n", core, (unsigned)RSR(dbreaka1),
          (unsigned)RSR(dbreakc1), (unsigned)RSR(atomctl), (unsigned)RSR(windowstart));
}
