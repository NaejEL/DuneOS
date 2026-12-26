/*
 * duneos/dsched_port.h — what a chip provides to the scheduler core (ADR 086).
 *
 * The port's "duneos/dsched_port_arch.h" defines DSCHED_NUM_CORES (1 to 8), DSCHED_PORT_CTX_BYTES and
 * DSCHED_STACK_ALIGN, and optionally the home cores of the two roles. It may define a function below as static
 * inline, with a macro of the same name. No function allocates or calls the core back, except as said.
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

/* Masks, on this core, every interrupt that may call the core. Nests through the returned state; what is pending
 * happens inside the restore. Both are compiler barriers: with one core they are the only lock. */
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
/* The one scheduler lock: interrupts off, never nested, acquire and release order.
 * FAIR: first asked, first served. delete and suspend release it and take it again in a loop until another core
 * has switched; an unfair lock could keep that core out for ever. */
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

/* This core goes through dsched_switch() now, or when its interrupts come back on. The handler:
 *   1. saves the outgoing context into its stack;
 *   2. leaves that stack;
 *   3. calls next = dsched_switch(saved), interrupts off;
 *   4. restores `next`.
 * With no current task (dsched_start()) it goes to step 3 at once with saved = NULL and does not return. */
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
