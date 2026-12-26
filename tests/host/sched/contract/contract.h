/*
 * contract.h — the port-contract suite of dsched_port.h (SPEC-SCHED-02, AC11).
 *
 * One suite, three places to run it: the PC port (contract_pc.c), QEMU's Cortex-M33 machines and the
 * RP2350. The suite never calls the scheduler core: contract_core.c is a stand-in that owns two tasks per
 * core and a ring switch, so that a failure is the port's and not the core's. The platform file supplies
 * what a port cannot do for itself.
 */
#ifndef DUNEOS_CONTRACT_H
#define DUNEOS_CONTRACT_H

#include <stdatomic.h>
#include <stdint.h>

#include "duneos/dsched_port.h"

void contract_puts(const char *s);
/* A clock that contract_clock_set() does not move, for the hang detector. */
uint64_t contract_wall_us(void);
/* Platform diagnostics printed when the suite finds the other core stuck. */
void contract_hang_dump(void);
void contract_exit(int rc) __attribute__((noreturn));
/* Moves the clock forward (test only), with no timer armed on any core. */
void contract_clock_set(uint64_t now_us);
/* Non-zero where the lock must serve a waiting core in turn (the PC test-and-set lock does not). */
extern const int contract_lock_handoff_required;
/* How many of the hand-off rounds may miss their turn: 0 on the chip, a few where the host can preempt a core. */
extern const unsigned contract_lock_handoff_misses_allowed;
/* Locked increments per core in the exclusion test: strict alternation of a fair lock costs a host context switch
 * per hand-off where the cores are threads of a loaded machine, so the figure is the platform's. */
extern const unsigned contract_lock_iters;
/* Non-zero where a timer interrupt whose deadline passed while masked is taken inside irq_restore: a level interrupt
 * of the hardware, as on the RP2350. QEMU raises SysTick from a timer of its main loop, which a loaded host runs late,
 * so there the test waits (bounded) for the delivery instead; that the interrupt is never lost is still checked. */
extern const int contract_timer_unmask_sync;
/* Kept alive by the suite wherever it waits or computes for long: a board's watchdog is fed from here. */
void contract_beat(void);
/* How long a core waits for the other before it says so and ends the run: shorter than the board's watchdog. */
extern const uint64_t contract_hang_us;
/* The test that starts, so that a reset in the middle of it can be named afterwards. */
void contract_test_started(const char *name);

/* The stand-in core (contract_core.c). */
extern volatile uint32_t contract_switches_from_main[DSCHED_NUM_CORES];
extern volatile uint32_t contract_switches_total[DSCHED_NUM_CORES];
extern volatile uint32_t contract_ipi_calls[DSCHED_NUM_CORES];
extern volatile uint32_t contract_ipi_seen[DSCHED_NUM_CORES];
extern _Atomic uint32_t  contract_ipi_req[DSCHED_NUM_CORES];
extern volatile uint32_t contract_timer_calls[DSCHED_NUM_CORES];
extern volatile uint64_t contract_timer_at[DSCHED_NUM_CORES];
extern volatile uint32_t contract_in_irq_in_timer[DSCHED_NUM_CORES];
extern volatile int      contract_timer_tick_mode[DSCHED_NUM_CORES];
extern volatile int      contract_regs_mode[DSCHED_NUM_CORES];   /* 0 voluntary switch, 1 wait for the tick */

/* The suite. Runs on each core's main task. */
void contract_run(unsigned core) __attribute__((noreturn));
void contract_partner_loop(unsigned core) __attribute__((noreturn));
/* The one switch point of the registers test, called from assembler. */
void contract_switch_point(void);
unsigned contract_regs_round(unsigned seed);

#endif
