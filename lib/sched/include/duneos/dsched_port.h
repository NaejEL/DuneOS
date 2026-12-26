/*
 * duneos/dsched_port.h — what a chip provides to the scheduler core (ADR 086, SPEC-SCHED-01 section 2).
 *
 * "duneos/dsched_port_arch.h" is found by the include path, as osal_backend.h is: each port (the
 * simulator, the PC port, a chip) has its own. It defines:
 *
 *   DSCHED_NUM_CORES        number of cores, 1 to 8, a compile-time constant
 *   DSCHED_PORT_CTX_BYTES   bytes the first context of a task occupies at the top of its stack
 *   DSCHED_STACK_ALIGN      alignment of a task stack, a power of two
 *
 * and may define the functions below as static inline. A port that does so also defines a macro of
 * the same name (`#define dsched_port_irq_off dsched_port_irq_off`), and this file then does not
 * declare the prototype. Optionally it defines DSCHED_ROLE_CORE_IO and DSCHED_ROLE_CORE_APP, the
 * home cores of the two roles; the defaults are 0 and DSCHED_NUM_CORES - 1.
 *
 * The same constraints hold for every function: no allocation, no call back into the core, except
 * those the table names.
 */
#ifndef DUNEOS_DSCHED_PORT_H
#define DUNEOS_DSCHED_PORT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "duneos/dsched_port_arch.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef DSCHED_NUM_CORES
#error "duneos/dsched_port_arch.h must define DSCHED_NUM_CORES"
#endif
#if DSCHED_NUM_CORES < 1 || DSCHED_NUM_CORES > 8
#error "DSCHED_NUM_CORES is 1 to 8"
#endif
#ifndef DSCHED_PORT_CTX_BYTES
#error "duneos/dsched_port_arch.h must define DSCHED_PORT_CTX_BYTES"
#endif
#ifndef DSCHED_STACK_ALIGN
#error "duneos/dsched_port_arch.h must define DSCHED_STACK_ALIGN"
#endif

#ifndef DSCHED_ROLE_CORE_IO
#define DSCHED_ROLE_CORE_IO   0u
#endif
#ifndef DSCHED_ROLE_CORE_APP
#define DSCHED_ROLE_CORE_APP  (DSCHED_NUM_CORES - 1u)
#endif

/* Interrupt state: what irq_off returned, to give back to irq_restore. */
typedef uint32_t dsched_irq_t;

/* --- Interrupts ------------------------------------------------------------------------------ */

/* Masks every interrupt that may call the core, on this core only. Returns the state to restore. Nests
 * through the returned state. Restoring to "on" lets a pending switch, timer or directed interrupt
 * happen, inside the call. Callable from a task and from an interrupt handler.
 *
 * irq_off and irq_restore are compiler barriers (on GCC and Clang an asm volatile with a "memory"
 * clobber, or a call the compiler cannot see through). With one core they are the only lock: the core
 * keeps every field in memory across them, and a port whose irq_off is an inline mask write without a
 * barrier lets the compiler move a read of a scheduler field out of the section it is in.
 * On several cores dsched_port_lock() and dsched_port_unlock() are barriers and acquire/release as well. */
#ifndef dsched_port_irq_off
dsched_irq_t dsched_port_irq_off(void);
#endif
#ifndef dsched_port_irq_restore
void dsched_port_irq_restore(dsched_irq_t state);
#endif
/* true inside an interrupt handler of this core, false in a task. */
#ifndef dsched_port_in_irq
bool dsched_port_in_irq(void);
#endif

/* --- Cores and the lock (N > 1 only: with DSCHED_NUM_CORES 1 the core never references them) --- */

/* The number of the calling core, below DSCHED_NUM_CORES. Valid while interrupts are off, or in a
 * handler: a task that is not masked may move. */
#if DSCHED_NUM_CORES > 1
#ifndef dsched_port_core_id
unsigned dsched_port_core_id(void);
#endif
/* The one scheduler lock. Called with interrupts off, never nested, never held across a call that
 * waits. lock has acquire order and unlock release order: what a core wrote before unlock, another
 * sees after its lock (C21).
 *
 * FAIR: cores get the lock in the order they asked for it, so a core that asks is bypassed at most once by
 * each other core (a ticket lock, or a queue lock). The core relies on it: dsched_task_delete() and
 * dsched_task_suspend() wait for another core's switch with their own interrupts off and release and take the
 * lock again in a loop, and evgrp_set() does the same between batches. With a lock that lets the core that has
 * just released it take it again (a bare test-and-set, a hardware spinlock register) the other core, which has
 * to take the lock for the switch the waiter is waiting for, can be kept out for ever, and both are dead.
 * The simulator and the explorer treat both calls as choice points. */
#ifndef dsched_port_lock
void dsched_port_lock(void);
#endif
#ifndef dsched_port_unlock
void dsched_port_unlock(void);
#endif
/* A directed interrupt. The target core runs dsched_on_ipi() as soon as its interrupts are on, even if
 * it is idle in dsched_port_idle_wait(). Two requests may merge into one call; none is lost. Not sent
 * to a core that has not called dsched_start(). Callable with the lock held. */
#ifndef dsched_port_ipi
void dsched_port_ipi(unsigned core);
#endif
#else
#define dsched_port_core_id() 0u
#endif

/* --- Time ------------------------------------------------------------------------------------ */

/* 64 bits, µs, never goes back, the same value on every core. */
#ifndef dsched_port_now_us
uint64_t dsched_port_now_us(void);
#endif
/* This core's one-shot timer. A deadline that has passed fires at once; UINT64_MAX disarms. A new call
 * replaces the old one. The interrupt runs dsched_on_timer() with this core's interrupts masked. A timer
 * that fires with nothing to do is harmless: the core arms it again. */
#ifndef dsched_port_timer_arm
void dsched_port_timer_arm(uint64_t deadline_us);
#endif

/* --- Context and switch ---------------------------------------------------------------------- */

/* Builds the first context of a task in its stack and returns the saved context to give to the port's
 * restore (what dsched_switch() returns). The task starts with its core's interrupts on and no lock
 * held, running entry(arg). When entry returns the context calls dsched_task_exit(). `stack` is the
 * lowest address, the context grows down from stack + size. */
#ifndef dsched_port_ctx_init
void *dsched_port_ctx_init(void *stack, uint32_t size, void (*entry)(void *), void *arg);
#endif

/* Q1 (a): the switch saves first, then chooses, off the outgoing stack.
 *
 * This core goes through dsched_switch() now, or as soon as its interrupts come back on; it never
 * does so while they are off. Several requests before the switch are one. The port's switch handler:
 *   1. saves the outgoing context completely, into the outgoing task's stack;
 *   2. leaves that stack (to a per-core stack, or the interrupt stack);
 *   3. calls next = dsched_switch(saved), interrupts off;
 *   4. restores the context `next` and runs it.
 * Until step 3 returns nothing in the core says the outgoing task has left its stack: a task that is
 * current on a core is in no ready queue, and no other core can start it. A wake that comes before the
 * switch changes only its state.
 * When the core has no current task (its first entry, from dsched_start()) the request enters step 3 at
 * once with saved = NULL, whatever the interrupt state, and does not return. */
#ifndef dsched_port_switch_request
void dsched_port_switch_request(void);
#endif

/* Called with interrupts off by the idle task. Sleeps until an interrupt arrives, and returns at once if
 * one is already pending (even masked): the idle loop tests for work, then calls this with no lock
 * held and no window between the two. */
#ifndef dsched_port_idle_wait
void dsched_port_idle_wait(void);
#endif

/* Never returns. For a state that cannot be: a blocking call in a handler, a damaged list, a stack
 * overflow nobody dealt with. `why` is a constant string. */
#ifndef dsched_port_panic
void dsched_port_panic(const char *why) __attribute__((noreturn));
#endif

#ifdef __cplusplus
}
#endif

#endif /* DUNEOS_DSCHED_PORT_H */
