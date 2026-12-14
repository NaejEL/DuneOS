#pragma once

#include <stdbool.h>
#include <stdint.h>

/*
 * BRICK-01: kernel liveness sections.
 *
 * The task watchdog only sees a task that spins and starves an idle task. A task
 * that is blocked forever on hardware (a TinyUSB MSC write, an SD transfer, a
 * CDC flush) leaves the idle tasks running and is invisible to it. A kernel path
 * that can wait on hardware therefore declares a bounded section around ONE
 * elementary operation: enter with a name and a budget, leave when done. A
 * checker running at high priority fires once for every section that went a whole
 * budget without progress.
 *
 * The criterion is lack of progress, not duration: an operation that is long but
 * observably advancing calls duneos_liveness_progress() and its budget restarts.
 *
 * Pure: no ESP-IDF, no FreeRTOS, the clock and the reboot action are injected, so
 * tests/host/test_liveness.c compiles the shipped source. Locking belongs to the
 * caller.
 */

#define DUNEOS_LIVENESS_SLOTS 8

typedef void (*duneos_liveness_fire_fn)(const char *name, void *ctx);

typedef struct {
    const char *name;
    uint32_t    start_ms;
    uint32_t    budget_ms;
    uint32_t    gen;
    bool        used;
    bool        fired;
} duneos_liveness_slot_t;

typedef struct {
    duneos_liveness_slot_t  slot[DUNEOS_LIVENESS_SLOTS];
    duneos_liveness_fire_fn fire;
    void                   *ctx;
} duneos_liveness_t;

void duneos_liveness_init(duneos_liveness_t *l, duneos_liveness_fire_fn fire, void *ctx);

/* Opens a section named `name` (it must outlive the section) with a budget of
 * `budget_ms`. Returns a token >= 1 for progress/leave, or -ENOSPC when every
 * slot is taken: the caller then runs unguarded, never blocked. A token carries
 * the slot's generation, so one left over after the slot was reused is ignored. */
int duneos_liveness_enter(duneos_liveness_t *l, const char *name,
                          uint32_t now_ms, uint32_t budget_ms);

/* The operation advanced: the section's budget restarts from `now_ms`. A stale
 * token, or a section that already fired, is ignored. */
void duneos_liveness_progress(duneos_liveness_t *l, int token, uint32_t now_ms);

/* Closes a section. A token of 0 or less, or a stale one, is ignored. */
void duneos_liveness_leave(duneos_liveness_t *l, int token);

/* Calls the fire hook once for each section whose budget has run out, and marks
 * it fired. Returns how many fired on this call. Wrap-safe over 2^32 ms. */
int duneos_liveness_check(duneos_liveness_t *l, uint32_t now_ms);
