#pragma once

#include <stdint.h>

/*
 * When a task that does I/O must hand IDLE0 the CPU. Every DuneOS task runs on core 0
 * above IDLE (ADR 060), so a chain of commands that never blocks for a tick leaves
 * the task watchdog's idle subscriber unfed. The decision is pure so
 * tests/host/test_idle_guard.c compiles the shipped source with a fake clock.
 *
 * The idle hook stamps the clock; a kernel I/O boundary asks, outside any lock,
 * whether to block. Every caller is asked while the stamp is stale, so two busy
 * tasks both block and IDLE0 gets a window; the first idle pass ends the staleness.
 * The state is one 32-bit word written by the idle hook, so no lock is needed.
 */

#define DUNEOS_IDLE_GUARD_BOUND_MS 1000u
#define DUNEOS_IDLE_GUARD_BLOCK_MS 2u

typedef struct {
    volatile uint32_t last_idle_ms;
    volatile uint32_t off;
} duneos_idle_guard_t;

void duneos_idle_guard_init(duneos_idle_guard_t *g, uint32_t now_ms);

/* No idle stamp will ever arrive (no hook could be registered): never ask to block. */
void duneos_idle_guard_disable(duneos_idle_guard_t *g);

void duneos_idle_guard_note_idle(duneos_idle_guard_t *g, uint32_t now_ms);

/* Milliseconds the caller must block for (at least one tick), or 0. */
uint32_t duneos_idle_guard_ask(duneos_idle_guard_t *g, uint32_t now_ms);

/* Called at the kernel's file and device I/O boundary, holding no lock. */
void duneos_idle_guard_point(void);

/* Starts the idle-side stamp; 0 or -errno. */
int duneos_idle_guard_start(void);
