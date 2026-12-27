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

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_intr_alloc.h"
#include "esp_timer.h"
#include "soc/interrupts.h"

#include "duneos/driver_init.h"
#include "duneos/klog.h"
#include "duneos/osal.h"

#include "osal_conformance.h"

#ifdef CONFIG_DUNEOS_NET
#include "duneos/hal_lwip.h"
#include "lwip/tcpip.h"
#endif
#ifdef CONFIG_DUNEOS_DRV_USB_CDC
/* TinyUSB's own header names its types as the OSAL does. */
void usbd_defer_func(void (*fn)(void *), void *arg, bool in_isr);
#endif

#define TAG "osal_conf"
#define RUNNER_STACK_BYTES 8192
#define RUNNER_PRIORITY    5

#define DONE_MARK "OSAL-CONFORMANCE-DONE"

#ifdef OSAL_BACKEND_DSCHED
#define PROBE(name) osal_dsched_ ## name
#else
#define PROBE(name) osal_freertos_ ## name
unsigned osal_freertos_task_sem_released(void);
bool osal_freertos_stack_overflow_dispatch(osal_task_t task, const char *name);
#endif

unsigned osal_conf_task_sem_released(void)
{
    return PROBE(task_sem_released)();
}

bool osal_conf_overflow_dispatch(osal_task_t task, const char *name)
{
    return PROBE(stack_overflow_dispatch)(task, name);
}

bool osal_conf_mutex_inherits(void)
{
    return true;
}

/* The faults are seeded in the FreeRTOS backend; the scheduler core has its own (tests/host/sched/mutants). */
#if OSAL_NUM_CORES > 1 && !defined(OSAL_BACKEND_DSCHED)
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

/* --- errno, one per task, whoever made the task ------------------------------------------------ *
 * The C library keeps errno in thread-local storage, which the scheduler's port lays out in each stack. The probe runs
 * inside the real tasks: this one, one of the kernel's, lwIP's and TinyUSB's where the image has them. */

typedef struct {
    const char *who;
    int        *at;          /* the task's own errno */
    uintptr_t   sp, stack;
    int         kept;        /* what it reads after the other tasks wrote theirs */
    osal_sem_t  done;
} errno_probe_t;

static void errno_look(void *arg)
{
    errno_probe_t *p = arg;
    p->at = &errno;
    p->sp = (uintptr_t)__builtin_frame_address(0);
    p->stack = osal_task_stack_start(NULL);
    osal_sem_give(p->done);
}

static void errno_task(void *arg)
{
    errno_probe_t *p = arg;
    errno = 77;
    errno_look(p);
    osal_delay_ms(100);
    p->kept = errno;
    osal_sem_give(p->done);
    osal_task_delete(NULL);
}

static bool errno_is_per_task(void)
{
    errno_probe_t p[4] = { { .who = "this task" }, { .who = "a kernel task" }, { .who = "lwIP's" },
                           { .who = "TinyUSB's" } };
    unsigned seen = 0;
    bool ok = true;
    osal_sem_t done = osal_sem_create_counting(8, 0);
    for (unsigned i = 0; i < 4u; i++) {
        p[i].done = done;
    }
    errno_look(&p[0]);
    osal_sem_take(done, 1000);
    errno = 55;
    const osal_task_config_t cfg = { .name = "errno", .func = errno_task, .arg = &p[1], .stack_size = 3072,
                                     .priority = RUNNER_PRIORITY, .core_id = OSAL_NUM_CORES - 1 };
    ok = osal_task_create(&cfg, NULL) == 0 && osal_sem_take(done, 1000) == 0;
#ifdef CONFIG_DUNEOS_NET
    ok = hal_lwip_start() == 0 && tcpip_callback(errno_look, &p[2]) == ERR_OK && osal_sem_take(done, 1000) == 0 && ok;
#endif
#ifdef CONFIG_DUNEOS_DRV_USB_CDC
    usbd_defer_func(errno_look, &p[3], false);
    ok = osal_sem_take(done, 1000) == 0 && ok;
#endif
    ok = osal_sem_take(done, 1000) == 0 && p[1].kept == 77 && errno == 55 && ok;
    for (unsigned i = 0; i < 4u; i++) {
        if (p[i].at == NULL) {
            continue;
        }
        /* In its own stack, above the frame that looked, and nobody else's. */
        bool own = (uintptr_t)p[i].at > p[i].sp && (uintptr_t)p[i].at < p[i].sp + 8192u && p[i].sp > p[i].stack;
        for (unsigned j = 0; j < i; j++) {
            own = own && p[j].at != p[i].at;
        }
        klog_i(TAG, "errno of %s: %p, stack from %p: %s", p[i].who, (void *)p[i].at, (void *)p[i].stack,
               own ? "its own" : "WRONG");
        ok = ok && own;
        seen++;
    }
    osal_sem_destroy(done);
    klog_i(TAG, "OSAL-CONFORMANCE-ERRNO tasks=%u %s", seen, ok ? "PASS" : "FAIL");
    printf("OSAL-CONFORMANCE-ERRNO tasks=%u %s\n", seen, ok ? "PASS" : "FAIL");
    return ok;
}

/* What the scheduler's image refuses: a C handler above level 1, a FreeRTOS call above the level the scheduler masks. */
static bool refusals_hold(void)
{
#ifdef OSAL_BACKEND_DSCHED_ESP_IDF
    intr_handle_t h = NULL;
    const bool level = esp_intr_alloc(ETS_FROM_CPU_INTR3_SOURCE, ESP_INTR_FLAG_LEVEL3, errno_look, NULL, &h) ==
                       ESP_ERR_NOT_SUPPORTED && h == NULL;
    uint32_t ps;
    __asm__ volatile("rsil %0, 4" : "=a"(ps));
    const BaseType_t r = xTaskNotifyFromISR(xTaskGetCurrentTaskHandle(), 1, eSetBits, NULL);
    __asm__ volatile("wsr.ps %0\n\trsync" : : "a"(ps));
    const bool call = r == pdFAIL && ulTaskNotifyTake(pdTRUE, 0) == 0u;
    klog_i(TAG, "OSAL-CONFORMANCE-REFUSALS level=%d call=%d %s", level, call, level && call ? "PASS" : "FAIL");
    printf("OSAL-CONFORMANCE-REFUSALS level=%d call=%d %s\n", level, call, level && call ? "PASS" : "FAIL");
    return level && call;
#else
    return true;
#endif
}

/* A task is deleted from the other core while it stops both for the flash, over and over: the delete returns, and the
 * flash is not left locked. The reads go to the chip itself, not through the cache, and change nothing. */
#define FLASH_KILLS 60

#ifdef OSAL_BACKEND_DSCHED_ESP_IDF
/* esp_flash.h, whose component the kernel does not require. */
esp_err_t esp_flash_read(void *chip, void *buffer, uint32_t address, uint32_t length);

static volatile unsigned s_flash_reads;

static void flash_reader(void *arg)
{
    (void)arg;
    uint32_t word[16];
    for (;;) {
        if (esp_flash_read(NULL, word, 0x1000, sizeof word) == ESP_OK) {
            s_flash_reads++;
        }
    }
}

static bool flash_survives_kills(void)
{
    unsigned stuck = 0;
    for (unsigned i = 0; i < FLASH_KILLS; i++) {
        osal_task_t h = NULL;
        const osal_task_config_t cfg = { .name = "flashrd", .func = flash_reader, .stack_size = 4096, .priority = 3,
                                         .core_id = OSAL_NUM_CORES - 1 };
        const unsigned before = s_flash_reads;
        if (osal_task_create(&cfg, &h) != 0) {
            return false;
        }
        for (unsigned ms = 0; ms < 1000u && s_flash_reads == before; ms++) {
            osal_delay_ms(1);
        }
        const bool reads = s_flash_reads != before;
        osal_delay_ms(i % 3u);
        osal_task_delete(h);
        uint32_t word = 0;
        stuck += esp_flash_read(NULL, &word, 0x1000, sizeof word) != ESP_OK || !reads;
    }
    klog_i(TAG, "OSAL-CONFORMANCE-FLASH-KILLS reads=%u stuck=%u %s", s_flash_reads, stuck, stuck == 0u ? "PASS" : "FAIL");
    printf("OSAL-CONFORMANCE-FLASH-KILLS reads=%u stuck=%u %s\n", s_flash_reads, stuck, stuck == 0u ? "PASS" : "FAIL");
    return stuck == 0u;
}
#else
static bool flash_survives_kills(void)
{
    return true;
}
#endif

/* The scheduler's own check of the requests between its cores (check.c), around the clause that makes them. */
extern void rtos_check_begin(void) __attribute__((weak));
extern bool rtos_check_end(void) __attribute__((weak));
static bool s_checking, s_requests_good = true;

/* Its image without the check must not pass for one that made it. */
static bool own_scheduler(void)
{
    extern void rtos_start_core0(void) __attribute__((weak));
    return rtos_start_core0 != NULL;
}

static void requests_checked(const char *clause, const char *name)
{
    (void)clause;
    if (rtos_check_begin == NULL) {
        s_requests_good = !own_scheduler();
        return;
    }
    if (s_checking) {
        s_checking = false;
        s_requests_good = rtos_check_end();
    }
    if (strcmp(name, "gives_and_wakes_are_the_same_number") == 0) {
        s_checking = true;
        rtos_check_begin();
    }
}

static void to_klog(const char *line)
{
    klog_i(TAG, "%s", line);
}

void osal_timing_run(void);

static void runner_task(void *arg)
{
    (void)arg;

    osal_delay_ms((uint32_t)CONFIG_DUNEOS_OSAL_CONFORMANCE_DELAY_S * 1000u);
    osal_conf_line_sink = to_klog;
    osal_conf_start_sink = requests_checked;

    printf("OSAL-CONFORMANCE-BEGIN cores=%d\n", OSAL_NUM_CORES);
    klog_i(TAG, "OSAL-CONFORMANCE-BEGIN cores=%d", OSAL_NUM_CORES);

    int rc = osal_conf_run("osal_conformance_target", false);

    requests_checked("", "");
    int run, failed, skipped;
    osal_conf_totals(&run, &failed, &skipped);
#if OSAL_NUM_CORES > 1
    klog_i(TAG, "C10 worst wait of a correct run: %u ms (limit 20)", (unsigned)osal_conf_boost_worst_wait_ms);
    klog_i(TAG, "OSAL-CONFORMANCE-WAKES of=600 late=%u worst_ms=%u", (unsigned)osal_conf_wakes_late, (unsigned)osal_conf_wakes_worst_ms);
    printf("OSAL-CONFORMANCE-WAKES of=600 late=%u worst_ms=%u\n", (unsigned)osal_conf_wakes_late, (unsigned)osal_conf_wakes_worst_ms);
#endif
    bool boost_caught = boost_fault_caught();
    bool delete_caught = delete_fault_caught();
    if (!errno_is_per_task() || !refusals_hold() || !flash_survives_kills() || !boost_caught || !delete_caught ||
        !s_requests_good) {
        rc = 1;
    }
    osal_timing_run();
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
