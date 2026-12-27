/*
 * osal_wake.c — where the time of a wake from one core to the other goes, in the conformance image of an ESP32 or
 * ESP32-S3. The points are put around the kernel by the linker (--wrap), at the same places in DuneOS's scheduler and
 * in FreeRTOS, so neither is changed to be measured:
 *   sent      the giver's core asks for the other one's interrupt
 *   entered   the first lines of that interrupt, before the registers are saved
 *   asked     its handler has asked for a switch
 *   scheduler the kernel is asked which task runs next
 *   chosen    it has answered
 */
#include "sdkconfig.h"

#if CONFIG_IDF_TARGET_ARCH_XTENSA && !CONFIG_FREERTOS_UNICORE

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "esp_attr.h"
#include "esp_cpu.h"
#include "esp_rom_sys.h"

#include "duneos/klog.h"
#include "duneos/osal.h"

#define ROUNDS   1000u
#define PRIORITY 20
#define ASLEEP_US 200u        /* the other core has gone back to its idle wait */

enum { GIVE, SENT, ENTERED, ASKED, SCHEDULER, CHOSEN, RUNS, POINTS };

static const char *const k_stage[POINTS] = {
    "whole wake", "give to request", "to interrupt entered", "to switch asked", "to scheduler", "to task chosen",
    "to task running",
};

static DRAM_ATTR volatile uint32_t s_at[POINTS];
static DRAM_ATTR volatile int s_far = -1;              /* the core that is woken, while a round is on */
DRAM_ATTR volatile uint32_t osal_wake_entered[2];      /* written by the vectors of FreeRTOS's image */

/* In order only: a tick or another interrupt of that core is not taken for the one that is measured. */
static IRAM_ATTR void hit(unsigned point, uint32_t cycles)
{
    if (s_far >= 0 && s_at[point] == 0u && s_at[point - 1u] != 0u &&
        (esp_cpu_get_core_id() == s_far) == (point != SENT)) {
        s_at[point] = cycles | 1u;
    }
}

#ifdef DUNEOS_OSAL_WAKE_DSCHED

void __real_dsched_port_ipi(unsigned core);
void IRAM_ATTR __wrap_dsched_port_ipi(unsigned core)
{
    hit(SENT, esp_cpu_get_cycle_count());
    __real_dsched_port_ipi(core);
}

void __real_dsched_on_ipi(void);
void IRAM_ATTR __wrap_dsched_on_ipi(void)
{
    __real_dsched_on_ipi();
    const uint32_t *cpu;
    __asm__ volatile("rsr.misc0 %0" : "=a"(cpu));
    hit(ENTERED, cpu[7]);                              /* DSCHED_XT_C_STAMP */
    hit(ASKED, esp_cpu_get_cycle_count());
}

void *__real_dsched_switch(void *saved);
void *IRAM_ATTR __wrap_dsched_switch(void *saved)
{
    hit(SCHEDULER, esp_cpu_get_cycle_count());
    void *next = __real_dsched_switch(saved);
    hit(CHOSEN, esp_cpu_get_cycle_count());
    return next;
}

#else

void __real_esp_crosscore_int_send_yield(int core);
void IRAM_ATTR __wrap_esp_crosscore_int_send_yield(int core)
{
    hit(SENT, esp_cpu_get_cycle_count());
    __real_esp_crosscore_int_send_yield(core);
}

void __real__frxt_setup_switch(void);
void IRAM_ATTR __wrap__frxt_setup_switch(void)
{
    __real__frxt_setup_switch();
    hit(ENTERED, osal_wake_entered[esp_cpu_get_core_id()]);
    hit(ASKED, esp_cpu_get_cycle_count());
}

void __real_vTaskSwitchContext(int core);
void IRAM_ATTR __wrap_vTaskSwitchContext(int core)
{
    hit(SCHEDULER, esp_cpu_get_cycle_count());
    __real_vTaskSwitchContext(core);
    hit(CHOSEN, esp_cpu_get_cycle_count());
}

#endif

/* --- Rounds ------------------------------------------------------------------------------------------------- */

typedef struct {
    osal_sem_t        go, left, done;
    volatile uint32_t waiting, ran;
    volatile uint32_t question, answer, far_cycles;
} bench_t;

#define EXCHANGES 8u

/* A core's counter may stop while it sleeps, so the two are compared after each wake: the shortest of eight
 * exchanges gives the difference. */
static uint32_t far_minus_near(bench_t *b)
{
    uint32_t best = UINT32_MAX, diff = 0;
    for (unsigned k = 0; k < EXCHANGES; k++) {
        const uint32_t n = b->question + 1u, t0 = esp_cpu_get_cycle_count();
        b->question = n;
        while (b->answer != n) {
        }
        const uint32_t took = esp_cpu_get_cycle_count() - t0;
        if (took < best) {
            best = took;
            diff = b->far_cycles - (t0 + took / 2u);
        }
    }
    return diff;
}

static void waiter(void *arg)
{
    bench_t *b = arg;
    for (uint32_t i = 1; i <= ROUNDS; i++) {
        b->waiting = i;
        osal_sem_take(b->go, OSAL_WAIT_FOREVER);
        const uint32_t now = esp_cpu_get_cycle_count();
        s_at[RUNS] = now | 1u;
        s_far = -1;
        uint32_t n = b->answer;
        b->ran = i;
        for (unsigned k = 0; k < EXCHANGES; k++) {
            n++;
            while (b->question != n) {
            }
            b->far_cycles = esp_cpu_get_cycle_count();
            b->answer = n;
        }
    }
    osal_sem_give(b->left);
    osal_task_delete(NULL);
}

/* The board's log, and the emulator's console. */
#define SAY(...)                               \
    do {                                       \
        char line[128];                        \
        snprintf(line, sizeof line, __VA_ARGS__); \
        klog_i("osal_wake", "%s", line);       \
        printf("%s\n", line);                  \
    } while (0)

static void report(int far, unsigned rounds, unsigned skipped, unsigned unmatched, const uint32_t *sum, const uint32_t *least,
                   const uint32_t *most, const uint32_t *worst)
{
    SAY("OSAL-WAKE to core %d: %u rounds, %u without a request, %u with counters that do not match, cycles at %u MHz", far,
        rounds, skipped, unmatched, (unsigned)esp_rom_get_cpu_ticks_per_us());
    for (unsigned p = 1; rounds != 0u && p <= POINTS; p++) {
        const unsigned s = p % POINTS;                 /* the whole wake last */
        SAY("OSAL-WAKE  %-21s mean %5u  least %5u  most %6u  in the worst round %6u", k_stage[s],
            (unsigned)(sum[s] / rounds), (unsigned)least[s], (unsigned)most[s], (unsigned)worst[s]);
    }
}

static void giver(void *arg)
{
    bench_t *b = arg;
    const int far = 1 - osal_core_id();
    const osal_task_config_t cfg = { .name = "woken", .func = waiter, .arg = b, .stack_size = 3072,
                                     .priority = PRIORITY, .core_id = far };
    uint32_t sum[POINTS] = { 0 }, least[POINTS], most[POINTS] = { 0 }, worst[POINTS] = { 0 };
    unsigned rounds = 0, skipped = 0, unmatched = 0;
    for (unsigned s = 0; s < POINTS; s++) {
        least[s] = UINT32_MAX;
    }
    if (osal_task_create(&cfg, NULL) != 0) {
        osal_sem_give(b->done);
        osal_task_delete(NULL);
    }
    for (uint32_t i = 1; i <= ROUNDS; i++) {
        while (b->waiting != i) {
        }
        esp_rom_delay_us(ASLEEP_US);
        for (unsigned p = 0; p < POINTS; p++) {
            s_at[p] = 0u;
        }
        s_at[GIVE] = esp_cpu_get_cycle_count() | 1u;
        s_far = far;
        osal_sem_give(b->go);
        while (b->ran != i) {
        }
        const uint32_t diff = far_minus_near(b);

        uint32_t took[POINTS];
        bool whole = true;
        for (unsigned p = 1; p < POINTS; p++) {
            whole = whole && s_at[p] != 0u;
            took[p] = s_at[p] - s_at[p - 1u];
        }
        if (!whole) {
            skipped++;
            continue;
        }
        took[ENTERED] -= diff;                         /* the one stage that starts on this core and ends there */
        took[GIVE] = s_at[RUNS] - (s_at[GIVE] + diff);
        if ((int32_t)took[ENTERED] < 0) {              /* an emulator that stood still while they were compared */
            unmatched++;
            continue;
        }
        rounds++;
        if (took[GIVE] > most[GIVE]) {
            for (unsigned p = 0; p < POINTS; p++) {
                worst[p] = took[p];
            }
        }
        for (unsigned p = 0; p < POINTS; p++) {
            sum[p] += took[p];
            least[p] = took[p] < least[p] ? took[p] : least[p];
            most[p] = took[p] > most[p] ? took[p] : most[p];
        }
    }
    osal_sem_take(b->left, OSAL_WAIT_FOREVER);
    report(far, rounds, skipped, unmatched, sum, least, most, worst);
    osal_sem_give(b->done);
    osal_task_delete(NULL);
}

void osal_wake_run(void)
{
    static bench_t s_bench[2];
    for (int far = 1; far >= 0; far--) {
        bench_t *b = &s_bench[far];
        b->go = osal_sem_create_binary();
        b->left = osal_sem_create_binary();
        b->done = osal_sem_create_binary();
        const osal_task_config_t cfg = { .name = "giver", .func = giver, .arg = b, .stack_size = 4096,
                                         .priority = PRIORITY, .core_id = 1 - far };
        if (osal_task_create(&cfg, NULL) == 0) {
            osal_sem_take(b->done, OSAL_WAIT_FOREVER);
        }
        osal_delay_ms(20);                             /* the last give has returned */
        osal_sem_destroy(b->go);
        osal_sem_destroy(b->left);
        osal_sem_destroy(b->done);
    }
}

#else

void osal_wake_run(void)
{
}

#endif
