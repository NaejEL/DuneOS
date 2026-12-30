/*
 * test_osal_conformance_faults.c — the two-core tests of the conformance suite
 * (osal_conformance_suite.c) against a backend with one fault seeded. Each test runs twice, on
 * the backend as it is (it must pass) and with a wrapper in front of one OSAL call that breaks
 * the clause the test is about (it must fail): a test that passes on a broken backend would prove
 * nothing on a target. The wrappers are link-time (--wrap), the backend and the suite are not
 * touched. One program per backend: the host pthread backend (FAULT_BACKEND_PTHREAD), where a
 * critical section is a call, and the FreeRTOS backend over the Posix port, where there is
 * priority inheritance to take away.
 */
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#ifdef FAULT_BACKEND_FREERTOS
#include "FreeRTOS.h"
#include "task.h"
#endif

#include "osal_conformance.h"

#ifdef FAULT_BACKEND_FREERTOS
unsigned osal_freertos_task_sem_released(void);
bool osal_freertos_stack_overflow_dispatch(osal_task_t task, const char *name);
unsigned osal_conf_task_sem_released(void) { return osal_freertos_task_sem_released(); }
bool osal_conf_overflow_dispatch(osal_task_t task, const char *name)
{
    return osal_freertos_stack_overflow_dispatch(task, name);
}
bool osal_conf_mutex_inherits(void) { return true; }
#else
unsigned osal_host_task_sem_released(void);
bool osal_host_stack_overflow_dispatch(osal_task_t task, const char *name);
unsigned osal_conf_task_sem_released(void) { return osal_host_task_sem_released(); }
bool osal_conf_overflow_dispatch(osal_task_t task, const char *name)
{
    return osal_host_stack_overflow_dispatch(task, name);
}
bool osal_conf_mutex_inherits(void) { return false; }
#endif

typedef enum {
    FAULT_NONE,
    FAULT_SEM_GIVE_LOST,
    FAULT_SEM_GIVE_TWICE,
    FAULT_MUTEX_NOT_TAKEN,
    FAULT_QUEUE_ITEM_LOST,
    FAULT_EVGRP_BIT_LOST,
    FAULT_DELETE_IGNORED,
    FAULT_SECTION_NOT_EXCLUSIVE,
    FAULT_UTIMER_STOP_IGNORED,
    FAULT_NO_PRIORITY_INHERITANCE,
} fault_t;

static volatile fault_t g_fault;
static volatile unsigned g_count;

int __real_osal_sem_give(osal_sem_t sem);
int __wrap_osal_sem_give(osal_sem_t sem)
{
    if (g_fault == FAULT_SEM_GIVE_LOST && ++g_count % 7 == 0) {
        return 0;
    }
    if (g_fault == FAULT_SEM_GIVE_TWICE && ++g_count % 100 == 0) {
        __real_osal_sem_give(sem);
    }
    return __real_osal_sem_give(sem);
}

int __real_osal_mutex_lock(osal_mutex_t mutex);
int __wrap_osal_mutex_lock(osal_mutex_t mutex)
{
    return g_fault == FAULT_MUTEX_NOT_TAKEN ? 0 : __real_osal_mutex_lock(mutex);
}

int __real_osal_queue_send(osal_queue_t queue, const void *item, uint32_t timeout_ms);
int __wrap_osal_queue_send(osal_queue_t queue, const void *item, uint32_t timeout_ms)
{
    if (g_fault == FAULT_QUEUE_ITEM_LOST && ++g_count % 50 == 0) {
        return 0;
    }
    return __real_osal_queue_send(queue, item, timeout_ms);
}

int __real_osal_evgrp_set(osal_evgrp_t group, uint32_t bits);
int __wrap_osal_evgrp_set(osal_evgrp_t group, uint32_t bits)
{
    if (g_fault == FAULT_EVGRP_BIT_LOST) {
        bits &= ~0x08u;
    }
    return __real_osal_evgrp_set(group, bits);
}

void __real_osal_task_delete(osal_task_t handle);
void __wrap_osal_task_delete(osal_task_t handle)
{
    if (g_fault == FAULT_DELETE_IGNORED && handle != NULL && handle != osal_task_current()) {
        return;
    }
    __real_osal_task_delete(handle);
}

int __real_osal_utimer_stop(osal_utimer_t timer);
int __wrap_osal_utimer_stop(osal_utimer_t timer)
{
    return g_fault == FAULT_UTIMER_STOP_IGNORED ? 0 : __real_osal_utimer_stop(timer);
}

int __real_osal_mutex_lock_timeout(osal_mutex_t mutex, uint32_t timeout_ms);
int __wrap_osal_mutex_lock_timeout(osal_mutex_t mutex, uint32_t timeout_ms)
{
    if (g_fault != FAULT_NO_PRIORITY_INHERITANCE) {
        return __real_osal_mutex_lock_timeout(mutex, timeout_ms);
    }
    /* A lock that polls never blocks in the RTOS, so no waiter ever donates its priority. */
    uint32_t t0 = osal_uptime_ms();
    while (osal_mutex_trylock(mutex) != 0) {
        if (osal_uptime_ms() - t0 >= timeout_ms) {
            return -ETIMEDOUT;
        }
        osal_delay_ms(1);
    }
    return 0;
}

#ifdef FAULT_BACKEND_PTHREAD
void __real_osal_critical_enter(osal_spinlock_t *lock);
void __wrap_osal_critical_enter(osal_spinlock_t *lock)
{
    if (g_fault == FAULT_SECTION_NOT_EXCLUSIVE) {
        sched_yield();
        return;
    }
    __real_osal_critical_enter(lock);
}

/* Gives the CPU away inside the section that excludes nobody: on a loaded PC each task could
 * otherwise run all its rounds in one time slice and never meet another. */
void osal_conf_inside_section(int round)
{
    if (g_fault == FAULT_SECTION_NOT_EXCLUSIVE && round < 20)
        nanosleep(&(struct timespec){ .tv_nsec = 1000000 }, NULL);
}

void __real_osal_critical_exit(osal_spinlock_t *lock);
void __wrap_osal_critical_exit(osal_spinlock_t *lock)
{
    if (g_fault != FAULT_SECTION_NOT_EXCLUSIVE) {
        __real_osal_critical_exit(lock);
    }
}
#endif

typedef struct {
    fault_t     fault;
    const char *what;
    const char *clause;
    const char *test;
} seeded_t;

static const seeded_t k_faults[] = {
    { FAULT_SEM_GIVE_LOST, "every 7th give is lost", "C11",
      "a_give_wakes_a_waiter_on_the_other_core_every_time" },
    { FAULT_SEM_GIVE_TWICE, "every 100th give counts twice", "C11", "gives_and_wakes_are_the_same_number" },
    { FAULT_MUTEX_NOT_TAKEN, "osal_mutex_lock takes nothing", "C10",
      "a_mutex_held_on_the_other_core_is_handed_over_and_excludes" },
    { FAULT_QUEUE_ITEM_LOST, "every 50th queue item is lost", "C12",
      "a_queue_carries_whole_items_in_order_between_cores" },
    { FAULT_EVGRP_BIT_LOST, "bit 3 never reaches the group", "C12",
      "event_group_bits_set_on_one_core_release_a_waiter_on_the_other" },
#ifdef FAULT_BACKEND_PTHREAD
    { FAULT_SECTION_NOT_EXCLUSIVE, "a critical section excludes nobody", "C9",
      "one_lock_contended_from_both_cores_admits_one_task_at_a_time" },
#endif
    { FAULT_UTIMER_STOP_IGNORED, "osal_utimer_stop does nothing", "C8",
      "timers_started_stopped_and_rearmed_from_either_core_keep_their_rules" },
#ifdef FAULT_BACKEND_FREERTOS
    { FAULT_NO_PRIORITY_INHERITANCE, "a mutex wait that never blocks in the RTOS", "C10",
      "a_waiter_boosts_a_holder_starved_on_the_holders_core" },
#endif
    /* Last: the victims it leaves running keep writing into the frame of the test that made them. */
    { FAULT_DELETE_IGNORED, "a delete of another task does nothing", "C2",
      "a_task_pinned_to_the_last_core_is_gone_and_leaves_nothing_after_each_delete" },
};

static int run_all(void)
{
    int bad = 0;

    for (unsigned i = 0; i < sizeof(k_faults) / sizeof(k_faults[0]); i++) {
        const seeded_t *f = &k_faults[i];

        g_fault = FAULT_NONE;
        int clean = osal_conf_run_one(f->clause, f->test);
        g_count = 0;
        g_fault = f->fault;
        int seeded = osal_conf_run_one(f->clause, f->test);
        g_fault = FAULT_NONE;

        int ok = clean == 0 && seeded == 1;
        printf("%s fault %s/%s: %s: clean run %d, seeded run %d\n", ok ? "CAUGHT" : "MISSED",
               f->clause, f->test, f->what, clean, seeded);
        fflush(stdout);
        bad |= !ok;
    }
    return bad;
}

#ifdef FAULT_BACKEND_FREERTOS
static void runner_task(void *arg)
{
    (void)arg;
    int rc = run_all();
    fflush(stdout);
    _exit(rc);
}

int main(void)
{
    if (xTaskCreate(runner_task, "runner", configMINIMAL_STACK_SIZE, NULL, 5, NULL) != pdPASS) {
        fprintf(stderr, "cannot create the runner task\n");
        return 2;
    }
    vTaskStartScheduler();
    return 2;
}
#else
int main(void)
{
    int rc = run_all();
    fflush(stdout);
    /* The seeded runs leave victims spinning on frames that are gone: leave without unwinding. */
    _exit(rc);
}
#endif
