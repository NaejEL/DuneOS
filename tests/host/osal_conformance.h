/*
 * osal_conformance.h — the runner side of the OSAL conformance suite.
 *
 * The suite (osal_conformance_suite.c) includes this header and duneos/osal.h
 * and nothing else of the project, so the same file can run against any
 * backend: the host pthread one and FreeRTOS-Kernel's GCC/Posix port. A test belongs to
 * one clause of ADR 050 ("OSAL-05: the backend contract") and carries a tag:
 * `portable` runs on every backend; `scheduler` needs priority preemption, time
 * slicing or a second core, and a backend may skip it (the runner prints each
 * skipped test by name). A test that needs a second core is not compiled when
 * OSAL_NUM_CORES < 2, so a one-core run neither runs nor lists it.
 */
#pragma once

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "duneos/osal.h"

typedef enum { OSAL_CONF_portable, OSAL_CONF_scheduler } osal_conf_tag_t;

void osal_conf_register(const char *clause, const char *name, osal_conf_tag_t tag, void (*fn)(void));
void osal_conf_check(bool ok, const char *file, int line, const char *expr);
void osal_conf_check_int(long got, long want, const char *file, int line, const char *expr);
void osal_conf_skip(const char *why);

#define OSAL_TEST(clause, tag, name)                                                         \
    static void conf_##clause##_##name(void);                                                \
    __attribute__((constructor)) static void conf_reg_##clause##_##name(void)                \
    {                                                                                        \
        osal_conf_register(#clause, #name, OSAL_CONF_##tag, conf_##clause##_##name);         \
    }                                                                                        \
    static void conf_##clause##_##name(void)

#define OSAL_CHECK(cond) osal_conf_check((cond), __FILE__, __LINE__, #cond)
#define OSAL_CHECK_INT(got, want) \
    osal_conf_check_int((long)(got), (long)(want), __FILE__, __LINE__, #got " == " #want)

/* Backend probes the runner supplies, since no portable API shows them:
 * osal_conf_task_sem_released() counts the per-task semaphores (osal_task_sem)
 * that a dying task's TLS destructor has released; osal_conf_overflow_dispatch()
 * makes the backend run its stack-overflow detection point for `task` and returns
 * what the kernel handler answered (false with no handler). */
unsigned osal_conf_task_sem_released(void);
bool osal_conf_overflow_dispatch(osal_task_t task, const char *name);

/* Runs every registered test, prints one line each and a summary, and returns the
 * process exit status: 0 when none failed and none was skipped, `portable` or not. A
 * backend with no scheduler passes skip_scheduler, which names each `scheduler` test
 * and is the only way to leave one out without failing the run. */
int osal_conf_run(const char *title, bool skip_scheduler);

/* Where a target main wants every result line as well (klog): set before osal_conf_run, NULL on
 * the host. The line has no trailing newline. */
extern void (*osal_conf_line_sink)(const char *line);

/* Called just before each test runs, with its clause and name: a target that can reset in the middle of a test keeps the
 * name, so that the next boot says which one it was. NULL on the host. */
extern void (*osal_conf_start_sink)(const char *clause, const char *name);

/* Runs the one registered test of that clause and name, prints its line and returns 0 passed, 1
 * failed, 2 skipped, -1 unknown: the seeded-fault programs, which run a test with and without a
 * fault in the backend. osal_conf_totals gives the counts of the last osal_conf_run. */
int osal_conf_run_one(const char *clause, const char *name);

/* C10: the waiter's wait for the mutex in the last round, and the longest wait of any round. */
extern volatile uint32_t osal_conf_boost_last_wait_ms;
extern volatile uint32_t osal_conf_boost_worst_wait_ms;
/* Same clause as the gives counted one by one: the wakes that took more than 20 ms, and the longest. A core that misses
 * the interrupt of the other one wakes by itself within 100 ms, so a late wake there is a lost interrupt. */
extern volatile uint32_t osal_conf_wakes_late;
extern volatile uint32_t osal_conf_wakes_worst_ms;
void osal_conf_totals(int *run, int *failed, int *skipped);

/* Whether the backend's osal_mutex donates its waiter's priority to a lower-priority holder (C5
 * says it is optional and declared by the backend): the runner supplies the answer. */
bool osal_conf_mutex_inherits(void);

#define OSAL_SKIP(why) do { osal_conf_skip(why); return; } while (0)

#define OSAL_CONF_STACK 8192u

/* Polls a flag a task sets; the runner's own task may not block longer than
 * `ms` on it. */
static inline bool osal_conf_wait_flag(volatile int *flag, uint32_t ms)
{
    for (uint32_t waited = 0; waited < ms; waited++) {
        if (*flag) {
            return true;
        }
        osal_delay_ms(1);
    }
    return *flag != 0;
}
