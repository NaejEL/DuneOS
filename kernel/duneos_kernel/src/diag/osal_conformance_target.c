/*
 * OSAL conformance on the target — compiled only into the opt-in diagnostic build
 * (`dbt flash kernel --conformance`, kconfig/sdkconfig.osal-conformance). It runs the same suite the
 * host runs (tests/host/osal_conformance_suite.c, compiled in place and not copied), scheduler
 * tests included, on this board's backend and cores, and prints one line per test and a last
 * line with the totals. It writes no file, opens no device and drives no pin.
 *
 * One run per boot, on its own task, after the boot settled: the suite creates and deletes
 * tasks of its own and must not share the cores with a boot in progress. The run replaces the
 * kernel's stack-overflow handler (clause C14 sets and removes one): the build is for a run and
 * a reflash, not for use.
 */

#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_timer.h"

#include "duneos/driver_init.h"
#include "duneos/klog.h"
#include "duneos/osal.h"

#include "osal_conformance.h"

#define TAG "osal_conf"
#define RUNNER_STACK_BYTES 8192
#define RUNNER_PRIORITY    5

#define DONE_MARK "OSAL-CONFORMANCE-DONE"

unsigned osal_freertos_task_sem_released(void);
bool osal_freertos_stack_overflow_dispatch(osal_task_t task, const char *name);

unsigned osal_conf_task_sem_released(void)
{
    return osal_freertos_task_sem_released();
}

bool osal_conf_overflow_dispatch(osal_task_t task, const char *name)
{
    return osal_freertos_stack_overflow_dispatch(task, name);
}

bool osal_conf_mutex_inherits(void)
{
    return true;
}

#if OSAL_NUM_CORES > 1
#define FAULT_MARK "OSAL-CONFORMANCE-FAULT"
extern volatile bool osal_freertos_diag_boost_yield;
extern volatile bool osal_freertos_diag_delete_stops_first;

/* The seeded fault, run once on the target: the donation of C10 made but the holder's core not
 * asked to switch. The suite's own test must fail on it, or its pass above proves nothing. Not
 * counted in the totals (osal_conf_run_one leaves them alone).
 *
 * With the request removed the holder runs only when something else makes its core choose again, and
 * such an event is not rare: any task that wakes above the hog and is placed on that core (the system
 * has tasks at 21 and above, and an unpinned one goes to the other core whenever the waker's core runs
 * something at least as high), or a tick that rotates equals. The suite's test therefore checks how
 * long the waiter waited (BOOST_PROMPT_MS), not only that it got the mutex, so that an event has to
 * land inside a few milliseconds to hide the fault, not anywhere in the 500 ms wait. A few tries
 * remain, never a result that depends on which services the boot started.
 *
 * The observer below records which task ran on the holder's core during the tries, so that a miss
 * names what rescued the holder instead of leaving it to a guess. It runs on the other core, reads the
 * core's current task and touches nothing of the holder's core. */
#define BOOST_FAULT_TRIES 4
#define OBS_MAX           48
#define OBS_PRIORITY      10
#define OBS_STACK_BYTES   3072
#define OBS_SPIN_US       800

typedef struct {
    int64_t  at_us;
    char     name[configMAX_TASK_NAME_LEN];
    uint8_t  prio;
} obs_entry_t;

static obs_entry_t       s_obs[OBS_MAX];
static volatile unsigned s_obs_n;
static volatile bool     s_obs_run;
static volatile bool     s_obs_done;

static void observer_task(void *arg)
{
    (void)arg;
    const BaseType_t far = OSAL_NUM_CORES - 1;
    TaskHandle_t last = NULL;
    const int64_t t0 = esp_timer_get_time();
    while (s_obs_run) {
        /* Reads for most of each tick and sleeps for the rest, so that the idle task of this core still runs
         * and its watchdog is fed; a task that runs on the other core for less than the sleep can go unseen. */
        const int64_t slice_end = esp_timer_get_time() + OBS_SPIN_US;
        while (s_obs_run && esp_timer_get_time() < slice_end) {
            TaskHandle_t now = xTaskGetCurrentTaskHandleForCore(far);
            if (now != last && s_obs_n < OBS_MAX) {
                obs_entry_t *e = &s_obs[s_obs_n];
                e->at_us = esp_timer_get_time() - t0;
                e->prio = (uint8_t)uxTaskPriorityGet(now);
                strlcpy(e->name, pcTaskGetName(now), sizeof e->name);
                s_obs_n++;
                last = now;
            }
        }
        vTaskDelay(1);
    }
    s_obs_done = true;
    vTaskDelete(NULL);
}

static void observer_start(void)
{
    s_obs_n = 0;
    s_obs_done = false;
    s_obs_run = true;
    xTaskCreatePinnedToCore(observer_task, "c10obs", OBS_STACK_BYTES, NULL, OBS_PRIORITY, NULL, 0);
}

static void observer_stop(void)
{
    s_obs_run = false;
    for (int i = 0; i < 1000 && !s_obs_done; i++) {
        osal_delay_ms(1);
    }
}

/* What ran on the holder's core, in order, without the hog and the holder themselves and without the
 * idle task: the candidates for whatever made that core choose again. */
static void observer_report(void)
{
    for (unsigned i = 0; i < s_obs_n; i++) {
        const obs_entry_t *e = &s_obs[i];
        if (strncmp(e->name, "c10b", 4) == 0 || strncmp(e->name, "IDLE", 4) == 0) {
            continue;
        }
        klog_i(TAG, FAULT_MARK " far core ran '%s' (prio %u) at +%lld us", e->name, (unsigned)e->prio,
               (long long)e->at_us);
    }
}

static bool boost_fault_caught(void)
{
    osal_freertos_diag_boost_yield = false;
    int r = 0;
    int tries = 0;
    for (; tries < BOOST_FAULT_TRIES && r != 1; tries++) {
        observer_start();
        r = osal_conf_run_one("C10", "a_waiter_boosts_a_holder_starved_on_the_holders_core");
        observer_stop();
        /* The first try is always reported: what ran on the holder's core while the waiter waited, whether the
         * fault was caught or not, so that a rescuer is named without waiting for a miss. */
        if (tries == 0 || r != 1) {
            klog_i(TAG, FAULT_MARK " try %d: %s, last waiter wait %u ms", tries + 1, r == 1 ? "caught" : "missed",
                   (unsigned)osal_conf_boost_last_wait_ms);
            observer_report();
        }
    }
    osal_freertos_diag_boost_yield = true;
    klog_i(TAG, FAULT_MARK " no_boost_yield %s after %d tries", r == 1 ? "CAUGHT" : "MISSED", tries);
    printf(FAULT_MARK " no_boost_yield %s\n", r == 1 ? "CAUGHT" : "MISSED");
    return r == 1;
}

/* The second: a delete of a task another core runs that does not stop it first (C2). The suite's
 * victim spins with interrupts on, so the core obeys the request to switch within microseconds and
 * a delete that does not wait rarely shows. This victim spins inside a critical section: the
 * request is taken only when the section ends, so a delete that returns without waiting for the
 * task to leave its core returns while it still counts. Run clean (must not move) and seeded
 * (must move). */
#define CRIT_ROUNDS     5
#define CRIT_SPIN_ITERS 40000u

typedef struct {
    volatile unsigned counter;
    volatile int      started;
} crit_victim_t;

static void critical_victim(void *raw)
{
    crit_victim_t *v = raw;
    osal_spinlock_t lock = OSAL_SPINLOCK_INIT;
    v->started = 1;
    for (;;) {
        osal_critical_enter(&lock);
        for (unsigned i = 0; i < CRIT_SPIN_ITERS; i++) {
            v->counter++;
        }
        osal_critical_exit(&lock);
    }
}

/* True when the victim kept counting after the delete returned, in any round. */
static bool critical_delete_moves(void)
{
    for (int round = 0; round < CRIT_ROUNDS; round++) {
        crit_victim_t v = { 0 };
        osal_task_t h = NULL;
        const osal_task_config_t cfg = {
            .name = "critvic", .func = critical_victim, .arg = &v, .stack_size = 4096,
            .priority = 2, .core_id = OSAL_NUM_CORES - 1,
        };
        if (osal_task_create(&cfg, &h) != 0) {
            return true;
        }
        for (int i = 0; i < 1000 && !v.started; i++) {
            osal_delay_ms(1);
        }
        osal_delay_ms(3);
        osal_task_delete(h);
        unsigned after = v.counter;
        osal_delay_ms(5);
        if (v.counter != after) {
            return true;
        }
    }
    return false;
}

static bool delete_fault_caught(void)
{
    bool clean_moves = critical_delete_moves();
    osal_freertos_diag_delete_stops_first = false;
    bool seeded_moves = critical_delete_moves();
    osal_freertos_diag_delete_stops_first = true;
    bool ok = !clean_moves && seeded_moves;
    klog_i(TAG, FAULT_MARK " delete_no_stop %s", ok ? "CAUGHT" : "MISSED");
    printf(FAULT_MARK " delete_no_stop %s\n", ok ? "CAUGHT" : "MISSED");
    return ok;
}
#else
static bool boost_fault_caught(void)
{
    return true;
}

static bool delete_fault_caught(void)
{
    return true;
}
#endif

static void to_klog(const char *line)
{
    klog_i(TAG, "%s", line);
}

static void runner_task(void *arg)
{
    (void)arg;

    osal_delay_ms((uint32_t)CONFIG_DUNEOS_OSAL_CONFORMANCE_DELAY_S * 1000u);
    osal_conf_line_sink = to_klog;

    printf("OSAL-CONFORMANCE-BEGIN cores=%d\n", OSAL_NUM_CORES);
    klog_i(TAG, "OSAL-CONFORMANCE-BEGIN cores=%d", OSAL_NUM_CORES);

    int rc = osal_conf_run("osal_conformance_target", false);

    int run, failed, skipped;
    osal_conf_totals(&run, &failed, &skipped);
#if OSAL_NUM_CORES > 1
    klog_i(TAG, "C10 worst wait of a correct run: %u ms (limit 20)", (unsigned)osal_conf_boost_worst_wait_ms);
#endif
    bool boost_caught = boost_fault_caught();
    bool delete_caught = delete_fault_caught();
    if (!boost_caught || !delete_caught) {
        rc = 1;
    }
    char last[96];
    snprintf(last, sizeof(last), DONE_MARK " cores=%d run=%d failed=%d skipped=%d verdict=%s",
             OSAL_NUM_CORES, run, failed, skipped, rc == 0 ? "PASS" : "FAIL");
    printf("%s\n", last);
    fflush(stdout);
    klog_i(TAG, "%s", last);

    osal_task_delete(NULL);
}

static void osal_conformance_register(void)
{
    const osal_task_config_t cfg = {
        .name       = "osal_conf",
        .func       = runner_task,
        .stack_size = RUNNER_STACK_BYTES,
        .priority   = RUNNER_PRIORITY,
        .core_id    = 0,
    };
    if (osal_task_create(&cfg, NULL) != 0) {
        klog_e(TAG, "cannot start the conformance task");
    }
}

DUNEOS_DRIVER_REGISTER(9, osal_conformance_register);
