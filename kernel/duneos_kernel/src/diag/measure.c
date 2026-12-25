/*
 * MEASURE-01 measurement build — compiled only with CONFIG_DUNEOS_DIAG_MEASURE (sdkconfig.measure,
 * reached through `dbt flash kernel --measure`, in build-<board>.measure/). Never a shipped
 * configuration. specs/SPEC-measure-01.md has the criteria, project/latency-ledger.md the
 * procedure and the results.
 *
 * What runs, per core:
 *   - a level-5 sampler (measure_hi5.S, Xtensa) stamps the interrupted PS and PC every period; a
 *     task drains the ring into two run trackers (interrupts masked at level 1+, and 3+);
 *   - a general-purpose timer interrupt, armed against an absolute schedule on a free-running
 *     counter, wakes the highest-priority task: its lateness against the schedule and the wake-up
 *     delay go into histograms, each paired with its own interrupt; a GPIO interrupt does the same
 *     when a pin is given, with every stamp on one clock the cores share;
 *   - a probe computation of about 1 ms every 20 ms, at the priority of an app, measures the share
 *     of a core an app really gets.
 * Flash writes and erases are timed by --wrap of the ESP-IDF calls (see CMakeLists.txt).
 *
 * Control: write `reset`, `dump` or `census` to /tmp/measure.ctl. Results: /run/measure and
 * /run/measure_census, and the same lines through klog (tag "meas") on the console.
 */

#include "sdkconfig.h"

#ifdef CONFIG_DUNEOS_DIAG_MEASURE

#include <errno.h>
#include <stddef.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "driver/gpio.h"
#include "driver/gptimer.h"
#include "esp_attr.h"
#include "esp_cpu.h"
#include "esp_flash.h"
#include "esp_intr_alloc.h"
#include "esp_private/esp_clk.h"
#include "esp_timer.h"

#include "board_config.h"
#include "duneos/ambient.h"
#include "duneos/driver_init.h"
#include "duneos/klog.h"
#include "duneos/osal.h"

#include "measure_fmt.h"
#include "measure_hist.h"
#include "measure_irq.h"
#include "measure_sched.h"

#if !configGENERATE_RUN_TIME_STATS || !configUSE_TRACE_FACILITY
#error "the measurement build needs FreeRTOS run-time statistics (sdkconfig.measure)"
#endif

#define TAG "meas"

#define CTL_PATH        "/tmp/measure.ctl"
#define REPORT_PATH     AMBIENT_STATE_DIR "/measure"
#define CENSUS_PATH     AMBIENT_STATE_DIR "/measure_census"
#define REPORT_AUTO_PATH AMBIENT_STATE_DIR "/measure_auto"
#define SETTLE_MS       3000
#define CTL_POLL_MS     250
#define TOP_RANKS       3u
#define NCORES          SOC_CPU_CORES_NUM

#define LATENCY_TICKS_PER_US   10u  /* the probe timers count 100 ns, whatever the CPU runs at */
#define ARM_MARGIN_TICKS   (20u * LATENCY_TICKS_PER_US)
#define STAMP_READS        64u
#define CLOCK_WINDOW_MS    200u
#define EV_BATCH           16u

#ifdef CONFIG_DUNEOS_DIAG_CPU_DFS
#define FREQ_FIXED 0   /* the CPU clock changes: nothing counted in CPU cycles can be turned into time */
#else
#define FREQ_FIXED 1
#endif

#define PRIO_TOP        (configMAX_PRIORITIES - 1)
#define PRIO_DRAIN      (configMAX_PRIORITIES - 3)
#define PRIO_APP        2        /* DUNEOS_APP_TASK_PRIORITY */
#define PRIO_CTL        1

#define SAMPLER_PERIOD_US   CONFIG_DUNEOS_MEASURE_SAMPLER_PERIOD_US
#define RING_SLOTS          (1u << CONFIG_DUNEOS_MEASURE_RING_LOG2)

#define WORK_PROBE_ITERATIONS 20000u
#define WORK_PROBE_PERIOD_MS  20

typedef struct {
    uint32_t save[4];
    volatile uint32_t head;
    uint32_t *ring;
    uint32_t mask;
    uint32_t period;
    uint32_t t_in;
    volatile uint32_t busy;
} measure_hi5_ctx_t;

_Static_assert(offsetof(measure_hi5_ctx_t, head) == 16, "measure_hi5.S offsets");
_Static_assert(offsetof(measure_hi5_ctx_t, ring) == 20, "measure_hi5.S offsets");
_Static_assert(offsetof(measure_hi5_ctx_t, mask) == 24, "measure_hi5.S offsets");
_Static_assert(offsetof(measure_hi5_ctx_t, period) == 28, "measure_hi5.S offsets");
_Static_assert(offsetof(measure_hi5_ctx_t, t_in) == 32, "measure_hi5.S offsets");
_Static_assert(offsetof(measure_hi5_ctx_t, busy) == 36, "measure_hi5.S offsets");

#if CONFIG_IDF_TARGET_ARCH_XTENSA
DRAM_ATTR measure_hi5_ctx_t measure_hi5_ctx0;
DRAM_ATTR measure_hi5_ctx_t measure_hi5_ctx1;
static DRAM_ATTR uint32_t s_ring[NCORES][RING_SLOTS * 2u];
#define HAVE_SAMPLER 1
static measure_hi5_ctx_t *ctx_of(int core)
{
    return core == 0 ? &measure_hi5_ctx0 : &measure_hi5_ctx1;
}
#else
#define HAVE_SAMPLER 0
#endif

typedef struct {
    measure_hist_t timer_task;
    measure_hist_t timer_isr;
    measure_hist_t gpio_task;
    measure_hist_t gpio_isr;
    measure_irq_t  irq[2];
    measure_evq_t  timer_ev;
    measure_evq_t  gpio_ev;
    uint32_t       tail;
    uint32_t       dropped;
    uint64_t       work_net_cycles;     /* what the probes took, the instrument's own interrupts taken out */
    uint64_t       work_own_cycles;
    uint64_t       work_probes;
    uint32_t       work_min_cycles;
    TaskHandle_t   top_task;
    uint32_t       period_ticks;
    uint64_t       timer_fired;
    uint64_t       timer_missed;
    uint32_t       timer_late_events;
    uint32_t       timer_skipped;
    uint32_t       timer_lost_base;
    uint32_t       gpio_paired;
    uint32_t       gpio_lost_base;
    uint32_t       entry_min_ticks;     /* the quickest interrupt entry seen: the floor of the dispatch cost */
    uint32_t       gpio_entry_min_ticks;
    volatile uint32_t entry_cycles;
    volatile uint32_t gpio_entry_cycles;
    volatile uint32_t own_timer_cycles;  /* cycles in the timer interrupt's callback, plus its dispatch estimated */
    volatile uint32_t own_gpio_cycles;
    uint64_t       own_timer_total;
    uint64_t       own_gpio_total;
    uint64_t       own_sampler_total;
    uint64_t       own_base[3];     /* sampler, timer, gpio at the last reset */
    uint32_t       own_timer_seen;
    uint32_t       own_gpio_seen;
    uint32_t       own_sampler_seen;
    volatile bool  reset_req;       /* the timer task clears its figures at its next wake-up */
    volatile bool  gpio_reset_req;
    volatile bool  work_reset_req;
    volatile bool  flush_pending;   /* discard the samples taken while a report ran */
    gptimer_handle_t timer;
    uint32_t       clk_mhz_x10;     /* the CPU clock against the timer's, over CLOCK_WINDOW_MS */
    uint32_t       clk_cycles_per_read;
    bool           clk_ok;
    bool           clk_done;
    uint64_t       idle_base_us;
    uint64_t       wall_base_us;
} core_state_t;

static core_state_t s_core[NCORES];
static uint32_t s_mhz;
static uint32_t s_run;
static uint64_t s_wall_base_us;
/* The clock the GPIO path's three stamps share: a free-running timer no core owns. */
static gptimer_handle_t s_clk;
static uint32_t s_clk_cycles_per_read;
typedef struct { uint64_t t_set; int target; } edge_t;
static edge_t s_edge[MEASURE_EDGE_HISTORY];
static volatile uint32_t s_edge_seq;     /* edges driven so far; the stimulus task is the only writer */
static uint32_t s_edge_served;           /* the last edge an interrupt took; the GPIO interrupt writes it */
static volatile uint32_t s_gpio_merged;
static uint32_t s_gpio_events_base;
static uint32_t s_gpio_merged_base;
static volatile int s_gpio_isr_core = -1;
static TaskHandle_t s_gpio_waiter[NCORES];
static int s_gpio_pin = CONFIG_DUNEOS_MEASURE_GPIO;

/* Flash: windows pushed from IRAM wrappers, drained by the control task. */
/* FLASH_OTHER: a stop window outside a wrapped write or erase (a legacy API, a second task). */
typedef enum { FLASH_OTHER = 0, FLASH_WRITE, FLASH_ERASE, FLASH_KINDS } flash_kind_t;

typedef struct {
    uint32_t caller_cycles;
    uint32_t cache_off_cycles;
    uint8_t  kind;
    uint8_t  core;
} flash_window_t;

#define FLASH_WINDOWS 128u

static DRAM_ATTR flash_window_t s_win[FLASH_WINDOWS];
static DRAM_ATTR volatile uint32_t s_win_head;
static DRAM_ATTR volatile uint8_t s_flash_kind;
static DRAM_ATTR uint32_t s_flash_t0, s_flash_t1;
static uint32_t s_win_tail;
static uint32_t s_win_lost;     /* windows overwritten before the drain read them */

typedef struct {
    measure_hist_t op;
    measure_hist_t caller_stop;
    measure_hist_t cache_off;
    uint32_t count;
    uint32_t bytes_max;
    uint64_t bytes_total;
    uint32_t stops;
    uint64_t stop_total_us;
} flash_stats_t;

static flash_stats_t s_flash[FLASH_KINDS];
/* A task pinned to one core, through the OSAL (ADR 078): the fork's pinned create stays in the backend. */
static void spawn_pinned(const char *name, osal_task_func_t fn, void *arg, uint32_t stack,
                         unsigned prio, int core, TaskHandle_t *out)
{
    osal_task_config_t cfg = {
        .name = name, .func = fn, .arg = arg, .stack_size = stack,
        .priority = (uint8_t)prio, .core_id = core,
    };
    osal_task_t handle = NULL;
    if (osal_task_create(&cfg, &handle) != 0)
        klog_e(TAG, "cannot start %s", name);
    if (out) *out = (TaskHandle_t)handle;
}

/* The report and the census take locks and print dozens of lines: bursts of short critical sections the
 * run would otherwise count as the system's own. Samples and timer events inside them are dropped. */
static volatile bool s_reporting;

static osal_spinlock_t s_flash_lock = OSAL_SPINLOCK_INIT;
static osal_spinlock_t s_own_lock = OSAL_SPINLOCK_INIT;

static inline uint32_t cycles(void)
{
    return esp_cpu_get_cycle_count();
}

static uint32_t units_from_cycles(uint32_t c)
{
    return measure_units_from_cycles(c, s_mhz ? s_mhz : 1u);
}

/* ---- flash hooks ---------------------------------------------------------------------------- */

extern void __real_spi_flash_disable_interrupts_caches_and_other_cpu(void);
extern void __real_spi_flash_enable_interrupts_caches_and_other_cpu(void);
extern esp_err_t __real_esp_flash_write(esp_flash_t *chip, const void *buffer, uint32_t address,
                                        uint32_t length);
extern esp_err_t __real_esp_flash_erase_region(esp_flash_t *chip, uint32_t start, uint32_t len);
extern esp_err_t __real_esp_flash_erase_chip(esp_flash_t *chip);

void IRAM_ATTR __wrap_spi_flash_disable_interrupts_caches_and_other_cpu(void)
{
    uint32_t t0 = cycles();
    __real_spi_flash_disable_interrupts_caches_and_other_cpu();
    s_flash_t0 = t0;
    s_flash_t1 = cycles();
}

void IRAM_ATTR __wrap_spi_flash_enable_interrupts_caches_and_other_cpu(void)
{
    uint32_t t2 = cycles();
    __real_spi_flash_enable_interrupts_caches_and_other_cpu();
    uint32_t t3 = cycles();

    uint32_t slot = s_win_head % FLASH_WINDOWS;
    s_win[slot].caller_cycles = t3 - s_flash_t0;
    s_win[slot].cache_off_cycles = t2 - s_flash_t1;
    s_win[slot].kind = s_flash_kind;
    s_win[slot].core = (uint8_t)esp_cpu_get_core_id();
    s_win_head = s_win_head + 1u;
}

static void flash_op_done(flash_kind_t kind, uint32_t bytes, int64_t t0_us)
{
    uint64_t us = (uint64_t)(esp_timer_get_time() - t0_us);
    osal_critical_enter(&s_flash_lock);
    flash_stats_t *f = &s_flash[kind];
    measure_hist_add(&f->op, us > UINT32_MAX / 4u ? UINT32_MAX : (uint32_t)us * 4u);
    f->count++;
    if (bytes > f->bytes_max) f->bytes_max = bytes;
    f->bytes_total += bytes;
    s_flash_kind = FLASH_OTHER;
    osal_critical_exit(&s_flash_lock);
}

esp_err_t __wrap_esp_flash_write(esp_flash_t *chip, const void *buffer, uint32_t address,
                                 uint32_t length)
{
    int64_t t0 = esp_timer_get_time();
    s_flash_kind = FLASH_WRITE;
    esp_err_t err = __real_esp_flash_write(chip, buffer, address, length);
    flash_op_done(FLASH_WRITE, length, t0);
    return err;
}

esp_err_t __wrap_esp_flash_erase_region(esp_flash_t *chip, uint32_t start, uint32_t len)
{
    int64_t t0 = esp_timer_get_time();
    s_flash_kind = FLASH_ERASE;
    esp_err_t err = __real_esp_flash_erase_region(chip, start, len);
    flash_op_done(FLASH_ERASE, len, t0);
    return err;
}

esp_err_t __wrap_esp_flash_erase_chip(esp_flash_t *chip)
{
    int64_t t0 = esp_timer_get_time();
    s_flash_kind = FLASH_ERASE;
    esp_err_t err = __real_esp_flash_erase_chip(chip);
    flash_op_done(FLASH_ERASE, 0, t0);
    return err;
}

static void flash_drain(void)
{
    uint32_t head = s_win_head;
    if (head - s_win_tail > FLASH_WINDOWS) {
        s_win_lost += head - FLASH_WINDOWS - s_win_tail;
        s_win_tail = head - FLASH_WINDOWS;
    }

    while (s_win_tail != head) {
        flash_window_t w = s_win[s_win_tail % FLASH_WINDOWS];
        s_win_tail++;
        if (w.kind >= FLASH_KINDS) continue;

        osal_critical_enter(&s_flash_lock);
        flash_stats_t *f = &s_flash[w.kind];
        f->stops++;
        if (FREQ_FIXED) {
            measure_hist_add(&f->caller_stop, units_from_cycles(w.caller_cycles));
            measure_hist_add(&f->cache_off, units_from_cycles(w.cache_off_cycles));
            f->stop_total_us += (uint64_t)w.caller_cycles / (s_mhz ? s_mhz : 1u);
        }
        osal_critical_exit(&s_flash_lock);
    }
}

/* ---- clocks ------------------------------------------------------------------------------------ */

static inline uint64_t clk_read(gptimer_handle_t t)
{
    unsigned long long v = 0;
    gptimer_get_raw_count(t, &v);
    return v;
}

static uint32_t units_from_ticks(uint64_t ticks)
{
    return measure_units_from_ticks(ticks, LATENCY_TICKS_PER_US);
}

/* The cheapest of STAMP_READS reads, in CPU cycles: what each stamp adds to a figure taken with it. */
static uint32_t read_cost_cycles(gptimer_handle_t t)
{
    uint32_t best = UINT32_MAX;
    (void)clk_read(t);
    for (uint32_t i = 0; i < STAMP_READS; i++) {
        uint32_t a = cycles();
        (void)clk_read(t);
        uint32_t d = cycles() - a;
        if (d < best) best = d;
    }
    return best;
}

/* The CPU clock measured against esp_timer, which does not depend on it, over a known window. A
 * pair is (cycle counter, microseconds) read within 3 us of each other, or tried again. */
static void clock_pair(uint32_t *cc, uint64_t *us)
{
    for (int tries = 0; tries < 50; tries++) {
        int64_t a = esp_timer_get_time();
        uint32_t c = cycles();
        int64_t b = esp_timer_get_time();
        *cc = c;
        *us = (uint64_t)(a + b) / 2u;
        if (b - a <= 3) return;
    }
}

static void clock_check(core_state_t *c)
{
    uint32_t cc0, cc1;
    uint64_t us0, us1;
    clock_pair(&cc0, &us0);
    vTaskDelay(pdMS_TO_TICKS(CLOCK_WINDOW_MS));
    clock_pair(&cc1, &us1);
    c->clk_mhz_x10 = measure_mhz_x10((uint32_t)(cc1 - cc0), us1 - us0);
    c->clk_cycles_per_read = read_cost_cycles(c->timer);
    c->clk_ok = !FREQ_FIXED || measure_mhz_ok(c->clk_mhz_x10, CONFIG_DUNEOS_MEASURE_EXPECT_MHZ);
    c->clk_done = true;
}

/* ---- timer interrupt to the top task ------------------------------------------------------------ */

/* The counter is never reloaded: each alarm is armed for a time software computed, so an alarm served
 * late says how late against the schedule, not against the counter's last wrap. */
static bool IRAM_ATTR on_timer_alarm(gptimer_handle_t timer, const gptimer_alarm_event_data_t *e,
                                     void *ctx)
{
    uint32_t t_in = cycles();
    core_state_t *c = ctx;
    measure_sched_t s = measure_sched_next(e->alarm_value, e->count_value, c->period_ticks,
                                           ARM_MARGIN_TICKS);
    gptimer_alarm_config_t next = { .alarm_count = s.next };
    gptimer_set_alarm_action(timer, &next);
    measure_evq_push(&c->timer_ev, e->alarm_value, e->count_value, s.missed,
                     s_reporting ? MEASURE_EV_SKIP : 0u);

    BaseType_t woken = pdFALSE;
    vTaskNotifyGiveFromISR(c->top_task, &woken);
    c->own_timer_cycles += (cycles() - t_in) + 2u * c->entry_cycles;
    return woken == pdTRUE;
}

static void floor_update(uint32_t *min_ticks, volatile uint32_t *cycles_out, uint64_t late_ticks)
{
    uint32_t t = late_ticks > UINT32_MAX ? UINT32_MAX : (uint32_t)late_ticks;
    if (*min_ticks != 0 && t >= *min_ticks) return;
    *min_ticks = t ? t : 1u;
    *cycles_out = (uint32_t)measure_cycles_from_ticks(t, LATENCY_TICKS_PER_US, s_mhz);
}

static void timer_stats_reset(core_state_t *c)
{
    measure_hist_reset(&c->timer_task);
    measure_hist_reset(&c->timer_isr);
    c->timer_fired = c->timer_missed = 0;
    c->timer_late_events = c->timer_skipped = 0;
    c->timer_lost_base = c->timer_ev.lost;
    c->reset_req = false;
}

static void top_task(void *arg)
{
    int core = (int)(intptr_t)arg;
    core_state_t *c = &s_core[core];
    measure_ev_t evs[EV_BATCH];

    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        uint64_t t = clk_read(c->timer);
        if (c->reset_req) timer_stats_reset(c);

        uint32_t n;
        while ((n = measure_evq_take(&c->timer_ev, t, evs, EV_BATCH)) > 0) {
            for (uint32_t i = 0; i < n; i++) {
                if (evs[i].flags & MEASURE_EV_SKIP) {
                    c->timer_skipped++;
                    continue;
                }
                uint64_t isr_late = evs[i].isr > evs[i].expected ? evs[i].isr - evs[i].expected : 0;
                uint64_t task_late = t > evs[i].expected ? t - evs[i].expected : 0;
                measure_hist_add(&c->timer_isr, units_from_ticks(isr_late));
                measure_hist_add(&c->timer_task, units_from_ticks(task_late));
                c->timer_fired++;
                c->timer_missed += evs[i].missed;
                if (evs[i].missed) c->timer_late_events++;
                if (evs[i].missed == 0 && FREQ_FIXED)
                    floor_update(&c->entry_min_ticks, &c->entry_cycles, isr_late);
            }
        }
    }
}

/* ---- GPIO interrupt to the top task --------------------------------------------------------------- */

static void IRAM_ATTR gpio_isr(void *arg)
{
    (void)arg;
    uint32_t t_in = cycles();
    uint64_t now = clk_read(s_clk);
    int here = (int)esp_cpu_get_core_id();
    s_gpio_isr_core = here;

    uint32_t seq = __atomic_load_n(&s_edge_seq, __ATOMIC_ACQUIRE);
    if (seq == s_edge_served) return;
    uint32_t first, merged;
    measure_edge_pair(seq, s_edge_served, &first, &merged);
    s_edge_served = seq;
    s_gpio_merged += merged;

    edge_t e = s_edge[first % MEASURE_EDGE_HISTORY];
    if (e.target < 0 || e.target >= NCORES || !s_gpio_waiter[e.target]) return;

    core_state_t *c = &s_core[e.target];
    measure_evq_push(&c->gpio_ev, e.t_set, now, 0, s_reporting ? MEASURE_EV_SKIP : 0u);
    BaseType_t woken = pdFALSE;
    vTaskNotifyGiveFromISR(s_gpio_waiter[e.target], &woken);
    s_core[here].own_gpio_cycles += (cycles() - t_in) + 2u * s_core[here].gpio_entry_cycles;
    if (woken) portYIELD_FROM_ISR();
}

static void gpio_stats_reset(core_state_t *c)
{
    measure_hist_reset(&c->gpio_task);
    measure_hist_reset(&c->gpio_isr);
    c->gpio_paired = 0;
    c->gpio_lost_base = c->gpio_ev.lost;
    c->gpio_reset_req = false;
}

static void gpio_task(void *arg)
{
    int core = (int)(intptr_t)arg;
    core_state_t *c = &s_core[core];
    measure_ev_t evs[EV_BATCH];

    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        uint64_t t = clk_read(s_clk);
        if (c->gpio_reset_req) gpio_stats_reset(c);

        uint32_t n;
        while ((n = measure_evq_take(&c->gpio_ev, t, evs, EV_BATCH)) > 0) {
            for (uint32_t i = 0; i < n; i++) {
                if (evs[i].flags & MEASURE_EV_SKIP) continue;
                uint64_t isr_late = evs[i].isr > evs[i].expected ? evs[i].isr - evs[i].expected : 0;
                uint64_t task_late = t > evs[i].expected ? t - evs[i].expected : 0;
                measure_hist_add(&c->gpio_isr, units_from_ticks(isr_late));
                measure_hist_add(&c->gpio_task, units_from_ticks(task_late));
                c->gpio_paired++;
                if (FREQ_FIXED) floor_update(&c->gpio_entry_min_ticks, &c->gpio_entry_cycles, isr_late);
            }
        }
    }
}

/* A low-priority generator on the pin's core: one edge per two ticks, alternating the target core.
 * Each edge's stamp and target are kept under its own number, so the interrupt that serves it finds
 * them even when the next edge has begun. */
static void gpio_stimulus_task(void *arg)
{
    (void)arg;
    int next = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(2));
        uint32_t seq = s_edge_seq + 1u;
        edge_t *e = &s_edge[seq % MEASURE_EDGE_HISTORY];
        e->target = next;
        next = (next + 1) % NCORES;
        e->t_set = clk_read(s_clk);
        __atomic_store_n(&s_edge_seq, seq, __ATOMIC_RELEASE);
        gpio_set_level((gpio_num_t)s_gpio_pin, 1);
        vTaskDelay(1);
        gpio_set_level((gpio_num_t)s_gpio_pin, 0);
    }
}

static esp_err_t clock_timer_start(void)
{
    gptimer_config_t cfg = {
        .clk_src = GPTIMER_CLK_SRC_DEFAULT,
        .direction = GPTIMER_COUNT_UP,
        .resolution_hz = LATENCY_TICKS_PER_US * 1000000u,
    };
    esp_err_t err = gptimer_new_timer(&cfg, &s_clk);
    if (err == ESP_OK) err = gptimer_enable(s_clk);
    if (err == ESP_OK) err = gptimer_start(s_clk);
    return err;
}

static void gpio_setup_task(void *arg)
{
    (void)arg;
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << s_gpio_pin,
        .mode = GPIO_MODE_INPUT_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_POSEDGE,
    };
    esp_err_t err = clock_timer_start();
    if (err == ESP_OK) err = gpio_config(&io);
    if (err == ESP_OK) {
        err = gpio_install_isr_service(0);
        if (err == ESP_ERR_INVALID_STATE) err = ESP_OK;
    }
    if (err == ESP_OK) err = gpio_isr_handler_add((gpio_num_t)s_gpio_pin, gpio_isr, NULL);
    if (err != ESP_OK) {
        klog_e(TAG, "gpio %d: %d, GPIO latency not measured", s_gpio_pin, (int)err);
        s_gpio_pin = -1;
        vTaskDelete(NULL);
        return;
    }
    gpio_set_level((gpio_num_t)s_gpio_pin, 0);
    s_clk_cycles_per_read = read_cost_cycles(s_clk);

    for (int core = 0; core < NCORES; core++) {
        char name[12];
        snprintf(name, sizeof(name), "mgpio%d", core);
        spawn_pinned(name, gpio_task, (void *)(intptr_t)core, 2048, PRIO_TOP, core, &s_gpio_waiter[core]);
    }
    spawn_pinned("mgpiogen", gpio_stimulus_task, NULL, 2048, PRIO_APP,
                 CONFIG_DUNEOS_MEASURE_GPIO_ISR_CORE, NULL);
    vTaskDelete(NULL);
}

/* ---- fixed computation ------------------------------------------------------------------------ */

static uint32_t IRAM_ATTR __attribute__((noinline)) fixed_work(uint32_t seed)
{
    uint32_t x = seed | 1u;
    for (uint32_t i = 0; i < WORK_PROBE_ITERATIONS; i++) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
    }
    return x;
}

/* One computation of about a millisecond every WORK_PROBE_PERIOD_MS, at an app's priority. Its
 * cycles, less what the instrument's own interrupts took during it, against the cheapest one seen
 * (the uncontended cost) are the share of a core an app that starts computing gets. It is a probe,
 * not a load: the duty cycle is 1 in 20. */
static volatile uint32_t s_work_sink; /* the result is observable, so the compiler cannot drop the loop */

/* Cycles the instrument's interrupts have taken on a core since boot, modulo 2^32: the sampler's
 * handler (counted inside it) and the timer and GPIO callbacks (dispatch estimated, see the ledger). */
static uint32_t own_cycles_now(int core)
{
    uint32_t sum = s_core[core].own_timer_cycles + s_core[core].own_gpio_cycles;
#if HAVE_SAMPLER
    sum += ctx_of(core)->busy;
#endif
    return sum;
}

/* Folds the wrapping 32-bit counters into 64-bit totals; the drain task does it every 5 ms. */
static void own_fold(int core)
{
    core_state_t *c = &s_core[core];
    osal_critical_enter(&s_own_lock);
#if HAVE_SAMPLER
    c->own_sampler_total = measure_acc32(c->own_sampler_total, ctx_of(core)->busy, &c->own_sampler_seen);
#endif
    c->own_timer_total = measure_acc32(c->own_timer_total, c->own_timer_cycles, &c->own_timer_seen);
    c->own_gpio_total = measure_acc32(c->own_gpio_total, c->own_gpio_cycles, &c->own_gpio_seen);
    osal_critical_exit(&s_own_lock);
}

/* Cycles of each kind since the last reset. */
static void own_since_reset(int core, uint64_t out[3])
{
    core_state_t *c = &s_core[core];
    own_fold(core);
    osal_critical_enter(&s_own_lock);
    out[0] = c->own_sampler_total - c->own_base[0];
    out[1] = c->own_timer_total - c->own_base[1];
    out[2] = c->own_gpio_total - c->own_base[2];
    osal_critical_exit(&s_own_lock);
}

static void work_task(void *arg)
{
    int core = (int)(intptr_t)arg;
    core_state_t *c = &s_core[core];
    uint32_t sink = 1;

    if (!FREQ_FIXED) vTaskDelete(NULL);
    TickType_t last = xTaskGetTickCount();

    for (;;) {
        vTaskDelayUntil(&last, pdMS_TO_TICKS(WORK_PROBE_PERIOD_MS));
        if (c->work_reset_req) {
            c->work_net_cycles = c->work_own_cycles = c->work_probes = 0;
            c->work_reset_req = false;
        }
        uint32_t o0 = own_cycles_now(core);
        uint32_t t0 = cycles();
        sink = fixed_work(sink);
        s_work_sink = sink;
        uint32_t d = cycles() - t0;
        uint32_t own = own_cycles_now(core) - o0;
        if (own > d / 2u) own = d / 2u;
        uint32_t net = d - own;
        if (c->work_min_cycles == 0 || net < c->work_min_cycles) c->work_min_cycles = net;
        c->work_net_cycles += net;
        c->work_own_cycles += own;
        c->work_probes++;
    }
}

/* ---- the sampler's drain ---------------------------------------------------------------------- */

#if HAVE_SAMPLER
static void sampler_arm(int core)
{
    measure_hi5_ctx_t *x = ctx_of(core);
    core_state_t *c = &s_core[core];
    x->ring = s_ring[core];
    x->mask = RING_SLOTS - 1u;
    x->period = SAMPLER_PERIOD_US * s_mhz;
    x->head = 0;
    c->tail = 0;

    uint32_t now;
    __asm__ volatile("rsr %0, ccount" : "=r"(now));
    uint32_t at = now + x->period;
    __asm__ volatile("wsr %0, ccompare2\n\tesync" :: "r"(at) : "memory");
    esp_cpu_intr_enable(1u << 16);
}

static void sampler_drain(int core)
{
    measure_hi5_ctx_t *x = ctx_of(core);
    core_state_t *c = &s_core[core];
    uint32_t head = x->head;

    if (s_reporting || c->flush_pending) {
        c->flush_pending = s_reporting;
        c->tail = head;
        measure_irq_discontinuity(&c->irq[0]);
        measure_irq_discontinuity(&c->irq[1]);
        return;
    }
    if (head - c->tail > RING_SLOTS) {
        c->dropped += head - c->tail - RING_SLOTS;
        c->tail = head;
        measure_irq_discontinuity(&c->irq[0]);
        measure_irq_discontinuity(&c->irq[1]);
        return;
    }
    while (c->tail != head) {
        uint32_t slot = c->tail & (RING_SLOTS - 1u);
        uint32_t w0 = s_ring[core][slot * 2u];
        uint32_t pc = s_ring[core][slot * 2u + 1u];
        if (x->head - c->tail > RING_SLOTS) {
            c->dropped++;
            measure_irq_discontinuity(&c->irq[0]);
            measure_irq_discontinuity(&c->irq[1]);
            c->tail = x->head;
            return;
        }
        uint32_t level = measure_irq_level_of_ps(w0);
        uint32_t cc = w0 & ~31u;
        measure_irq_feed(&c->irq[0], cc, level, pc);
        measure_irq_feed(&c->irq[1], cc, level, pc);
        c->tail++;
    }
}
#endif

static void drain_task(void *arg)
{
    int core = (int)(intptr_t)arg;
    if (!FREQ_FIXED) vTaskDelete(NULL);
#if HAVE_SAMPLER
    sampler_arm(core);
#endif
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(5));
#if HAVE_SAMPLER
        sampler_drain(core);
#endif
        own_fold(core);
    }
}

static void timer_setup_task(void *arg)
{
    int core = (int)(intptr_t)arg;
    core_state_t *c = &s_core[core];

    c->period_ticks = CONFIG_DUNEOS_MEASURE_TIMER_PERIOD_US * LATENCY_TICKS_PER_US;
    gptimer_config_t cfg = {
        .clk_src = GPTIMER_CLK_SRC_DEFAULT,
        .direction = GPTIMER_COUNT_UP,
        .resolution_hz = LATENCY_TICKS_PER_US * 1000000u,
        .intr_priority = CONFIG_DUNEOS_MEASURE_TIMER_LEVEL,
    };
    gptimer_alarm_config_t alarm = { .alarm_count = c->period_ticks };
    gptimer_event_callbacks_t cbs = { .on_alarm = on_timer_alarm };

    esp_err_t err = gptimer_new_timer(&cfg, &c->timer);
    if (err == ESP_OK) err = gptimer_register_event_callbacks(c->timer, &cbs, c);
    if (err == ESP_OK) err = gptimer_enable(c->timer);
    if (err == ESP_OK) err = gptimer_set_alarm_action(c->timer, &alarm);
    if (err == ESP_OK) err = gptimer_start(c->timer);
    if (err != ESP_OK) klog_e(TAG, "core %d: timer latency not measured (%d)", core, (int)err);
    else clock_check(c);
    vTaskDelete(NULL);
}

/* ---- report ----------------------------------------------------------------------------------- */

static uint64_t run_time_of(const char *name)
{
    UBaseType_t n = uxTaskGetNumberOfTasks();
    TaskStatus_t *st = malloc(n * sizeof(*st));
    if (!st) return 0;
    configRUN_TIME_COUNTER_TYPE total = 0;
    n = uxTaskGetSystemState(st, n, &total);
    uint64_t t = 0;
    for (UBaseType_t i = 0; i < n; i++)
        if (strcmp(st[i].pcTaskName, name) == 0) t = st[i].ulRunTimeCounter;
    free(st);
    return t;
}

typedef struct {
    int fd;
    uint32_t lines;     /* lines produced, written or not */
    uint32_t dropped;   /* lines the file did not get (a failed write, or too long for its buffer) */
} text_t;

#define LINE_MAX_LEN 199

static void add_line(text_t *t, char *line, int n)
{
    if (n <= 0) return;
    klog_i(TAG, "%s", line);
    t->lines++;
    if (n > LINE_MAX_LEN || t->fd < 0) {
        t->dropped++;
        return;
    }
    line[n] = '\n';
    if (write(t->fd, line, (size_t)n + 1u) != (ssize_t)n + 1) t->dropped++;
}

static void add_hist(text_t *t, const char *name, int core, const measure_hist_t *h)
{
    if (h->n == 0) return;
    char line[LINE_MAX_LEN + 2];
    add_line(t, line, measure_fmt_hist(line, sizeof(line), name, core, h));
}

static int open_out(text_t *t, const char *path)
{
    mkdir(AMBIENT_STATE_DIR, 0755);
    t->fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    t->lines = t->dropped = 0;
    if (t->fd < 0) {
        klog_w(TAG, "cannot write %s: %s", path, strerror(errno));
        return -errno;
    }
    return 0;
}

static void close_out(text_t *t)
{
    if (t->fd >= 0) close(t->fd);
    t->fd = -1;
}

static void report_window(bool open)
{
    s_reporting = open;
    if (!open)
        for (int core = 0; core < NCORES; core++) s_core[core].flush_pending = true;
}

static void idle_name_of(char *out, size_t n, int core)
{
    snprintf(out, n, NCORES > 1 ? "IDLE%d" : "IDLE", core);
}

static void report_core(text_t *t, int core, uint64_t wall_us)
{
    core_state_t *c = &s_core[core];
    char line[LINE_MAX_LEN + 2];

    add_line(t, line, measure_fmt_clock(line, sizeof(line), core, CONFIG_DUNEOS_MEASURE_EXPECT_MHZ,
                                        s_mhz, c->clk_done ? c->clk_mhz_x10 : 0,
                                        CLOCK_WINDOW_MS,
                                        c->clk_done ? c->clk_cycles_per_read * 1000u / (s_mhz ? s_mhz : 1u) : 0,
                                        c->clk_done && c->clk_ok, FREQ_FIXED));
    add_line(t, line, measure_fmt_timer(line, sizeof(line), core,
                                        CONFIG_DUNEOS_MEASURE_TIMER_PERIOD_US, c->timer_fired,
                                        c->timer_missed, c->timer_late_events,
                                        c->timer_ev.lost - c->timer_lost_base, c->timer_skipped,
                                        FREQ_FIXED ? units_from_ticks(c->entry_min_ticks) : 0));
    add_hist(t, "timer_task", core, &c->timer_task);
    add_hist(t, "timer_isr", core, &c->timer_isr);
    add_hist(t, "gpio_task", core, &c->gpio_task);
    add_hist(t, "gpio_isr", core, &c->gpio_isr);

    uint64_t own[3] = { 0, 0, 0 };
    if (FREQ_FIXED) own_since_reset(core, own);

#if HAVE_SAMPLER
    for (int k = 0; k < 2 && FREQ_FIXED; k++) {
        add_line(t, line, measure_fmt_irq(line, sizeof(line), core, &c->irq[k], c->timer_isr.max,
                                          SAMPLER_PERIOD_US));
        for (uint32_t r = 1; r <= TOP_RANKS; r++) {
            if (c->irq[k].top[r - 1u].len_cycles == 0) break;
            add_line(t, line, measure_fmt_irq_top(line, sizeof(line), core, &c->irq[k], r));
        }
    }
    if (FREQ_FIXED)
        add_line(t, line, snprintf(line, sizeof(line),
            "measure: sampler core=%d dropped=%u samples_head=%u", core, (unsigned)c->dropped,
            (unsigned)ctx_of(core)->head));
#endif

    char idle_name[8];
    idle_name_of(idle_name, sizeof(idle_name), core);
    uint64_t idle_us = run_time_of(idle_name) - c->idle_base_us;
    uint64_t mhz = s_mhz ? s_mhz : 1u;
    uint64_t own_us = own[0] / mhz + own[1] / mhz + own[2] / mhz;
    add_line(t, line, measure_fmt_cpu(line, sizeof(line), core, wall_us, idle_us,
                                      FREQ_FIXED ? own_us : MEASURE_NO_OWN));
    if (!FREQ_FIXED) return;

    uint64_t wall_cycles = wall_us * mhz;
    add_line(t, line, measure_fmt_ownisr(line, sizeof(line), core,
                                         measure_pct_x10(own[0], wall_cycles),
                                         measure_pct_x10(own[1], wall_cycles),
                                         measure_pct_x10(own[2], wall_cycles)));
    add_line(t, line, measure_fmt_work(line, sizeof(line), core,
                                       c->work_probes * (uint64_t)c->work_min_cycles,
                                       c->work_net_cycles, c->work_own_cycles, c->work_probes,
                                       s_mhz));
}

static void report(bool automatic)
{
    report_window(true);
    flash_drain();
    s_mhz = (uint32_t)(esp_clk_cpu_freq() / 1000000);

    text_t t = { .fd = -1 };
    open_out(&t, automatic ? REPORT_AUTO_PATH : REPORT_PATH);
    char line[LINE_MAX_LEN + 2];
    uint64_t now_us = (uint64_t)esp_timer_get_time();
    uint64_t wall_us = now_us - s_wall_base_us;

    add_line(&t, line, measure_fmt_begin(line, sizeof(line), s_run, DUNEOS_BOARD_NAME, s_mhz,
                                         NCORES, (uint32_t)(now_us / 1000000u),
                                         HAVE_SAMPLER && FREQ_FIXED ? SAMPLER_PERIOD_US : 0,
                                         automatic ? "auto" : "dump", FREQ_FIXED));
    add_line(&t, line, snprintf(line, sizeof(line),
        "measure: config timer_level=%d timer_period_us=%d gpio_pin=%d gpio_isr_core=%d "
        "run_time_stats=1 sampler=%s ring_slots=%u",
        CONFIG_DUNEOS_MEASURE_TIMER_LEVEL, CONFIG_DUNEOS_MEASURE_TIMER_PERIOD_US, s_gpio_pin,
        s_gpio_isr_core, HAVE_SAMPLER && FREQ_FIXED ? "level5" : "none",
        HAVE_SAMPLER && FREQ_FIXED ? (unsigned)RING_SLOTS : 0u));

    for (int core = 0; core < NCORES; core++) report_core(&t, core, wall_us);

    if (s_gpio_pin >= 0) {
        uint32_t lost = 0, paired = 0;
        for (int core = 0; core < NCORES; core++) {
            lost += s_core[core].gpio_ev.lost - s_core[core].gpio_lost_base;
            paired += s_core[core].gpio_paired;
        }
        add_line(&t, line, measure_fmt_gpio(line, sizeof(line), s_edge_seq - s_gpio_events_base,
                                            paired, s_gpio_merged - s_gpio_merged_base, lost,
                                            s_clk_cycles_per_read * 1000u / (s_mhz ? s_mhz : 1u)));
    }

    static const char *const op_name[FLASH_KINDS] = { "other", "write", "erase" };
    for (int k = FLASH_OTHER; k < FLASH_KINDS; k++) {
        flash_stats_t *f = &s_flash[k];
        if (f->count == 0 && f->stops == 0) continue;
        add_line(&t, line, measure_fmt_flash(line, sizeof(line), op_name[k], f->count,
                                             f->bytes_max, f->bytes_total, f->stops,
                                             FREQ_FIXED ? f->stop_total_us : MEASURE_NO_OWN, s_win_lost));
        char nm[40];
        snprintf(nm, sizeof(nm), "flash_%s_op", op_name[k]);
        add_hist(&t, nm, -1, &f->op);
        if (!FREQ_FIXED) continue;
        snprintf(nm, sizeof(nm), "flash_%s_stop", op_name[k]);
        add_hist(&t, nm, -1, &f->caller_stop);
        snprintf(nm, sizeof(nm), "flash_%s_cache_off", op_name[k]);
        add_hist(&t, nm, -1, &f->cache_off);
    }
    uint32_t lines = t.lines, dropped = t.dropped;
    int n = measure_fmt_end(line, sizeof(line), lines, dropped);
    if (n > 0) {
        klog_i(TAG, "%s", line);
        line[n] = '\n';
        if (t.fd >= 0) (void)!write(t.fd, line, (size_t)n + 1u);
    }
    close_out(&t);
    report_window(false);
}

static void census(void)
{
    report_window(true);
    text_t t = { .fd = -1 };
    open_out(&t, CENSUS_PATH);
    char line[LINE_MAX_LEN + 2];

    UBaseType_t n = uxTaskGetNumberOfTasks();
    TaskStatus_t *st = malloc(n * sizeof(*st));
    if (st) {
        configRUN_TIME_COUNTER_TYPE total = 0;
        n = uxTaskGetSystemState(st, n, &total);
        for (UBaseType_t i = 0; i < n; i++) {
            static const char state_char[] = { 'R', 'r', 'B', 'S', 'D', 'I' };
            unsigned s = (unsigned)st[i].eCurrentState;
            int core = st[i].xCoreID == tskNO_AFFINITY ? -1 : (int)st[i].xCoreID;
            add_line(&t, line, measure_fmt_task(line, sizeof(line), st[i].pcTaskName, core,
                                                (uint32_t)st[i].uxCurrentPriority,
                                                (uint32_t)(st[i].ulRunTimeCounter / 1000u),
                                                s < sizeof(state_char) ? state_char[s] : '?'));
        }
        free(st);
    }

    char *dump = NULL;
    size_t dump_len = 0;
    FILE *f = open_memstream(&dump, &dump_len);
    if (f) {
        esp_intr_dump(f);
        fclose(f);
        int core = 0;
        for (char *p = dump; p && *p;) {
            char *nl = strchr(p, '\n');
            if (nl) *nl = '\0';
            int c = measure_intr_dump_core(p);
            if (c >= 0) core = c;
            else add_line(&t, line, measure_fmt_intr(line, sizeof(line), core, p));
            p = nl ? nl + 1 : NULL;
        }
        free(dump);
    }
    uint32_t lines = t.lines, dropped = t.dropped;
    int e = measure_fmt_census_end(line, sizeof(line), lines, dropped);
    if (e > 0) {
        klog_i(TAG, "%s", line);
        line[e] = '\n';
        if (t.fd >= 0) (void)!write(t.fd, line, (size_t)e + 1u);
    }
    close_out(&t);
    report_window(false);
}

static void do_reset(void)
{
    flash_drain();
    s_mhz = (uint32_t)(esp_clk_cpu_freq() / 1000000);
    s_run++;
    s_wall_base_us = (uint64_t)esp_timer_get_time();
    for (int core = 0; core < NCORES; core++) {
        core_state_t *c = &s_core[core];
        c->reset_req = true;
        c->gpio_reset_req = true;
        c->work_reset_req = true;
        measure_irq_reset(&c->irq[0]);
        measure_irq_reset(&c->irq[1]);
        c->dropped = 0;
        own_fold(core);
        osal_critical_enter(&s_own_lock);
        c->own_base[0] = c->own_sampler_total;
        c->own_base[1] = c->own_timer_total;
        c->own_base[2] = c->own_gpio_total;
        osal_critical_exit(&s_own_lock);
        char idle_name[8];
        idle_name_of(idle_name, sizeof(idle_name), core);
        c->idle_base_us = run_time_of(idle_name);
    }
    s_gpio_events_base = s_edge_seq;
    s_gpio_merged_base = s_gpio_merged;
    osal_critical_enter(&s_flash_lock);
    memset(s_flash, 0, sizeof(s_flash));
    s_win_lost = 0;
    osal_critical_exit(&s_flash_lock);
    klog_i(TAG, "reset, run %u", (unsigned)s_run);
}

static int read_control(char *word, size_t n)
{
    int fd = open(CTL_PATH, O_RDONLY);
    if (fd < 0) return 0;
    ssize_t r = read(fd, word, n - 1u);
    close(fd);
    if (r <= 0) return 0;
    unlink(CTL_PATH);
    word[r] = '\0';
    for (ssize_t i = 0; i < r; i++)
        if (word[i] == '\n' || word[i] == '\r') { word[i] = '\0'; break; }
    return 1;
}

static void control_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(SETTLE_MS));

    do_reset();
    census();
    klog_i(TAG, "ready: write reset, dump or census to " CTL_PATH);

    uint32_t since_dump_ms = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(CTL_POLL_MS));
        s_mhz = (uint32_t)(esp_clk_cpu_freq() / 1000000);
        flash_drain();
        since_dump_ms += CTL_POLL_MS;

        char word[16];
        if (read_control(word, sizeof(word))) {
            if (strcmp(word, "reset") == 0) do_reset();
            else if (strcmp(word, "dump") == 0) { report(false); since_dump_ms = 0; }
            else if (strcmp(word, "census") == 0) census();
            else klog_w(TAG, "unknown control word '%s'", word);
        }
#if CONFIG_DUNEOS_MEASURE_DUMP_S > 0
        if (since_dump_ms >= CONFIG_DUNEOS_MEASURE_DUMP_S * 1000u) {
            report(true);
            since_dump_ms = 0;
        }
#endif
    }
}

static void measure_start_tasks(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(SETTLE_MS / 2));
    s_mhz = (uint32_t)(esp_clk_cpu_freq() / 1000000);

    for (int core = 0; core < NCORES; core++) {
        measure_irq_init(&s_core[core].irq[0], 1, SAMPLER_PERIOD_US * s_mhz, s_mhz);
        measure_irq_init(&s_core[core].irq[1], 3, SAMPLER_PERIOD_US * s_mhz, s_mhz);
    }

    for (int core = 0; core < NCORES; core++) {
        char name[12];
        void *id = (void *)(intptr_t)core;

        snprintf(name, sizeof(name), "mtop%d", core);
        spawn_pinned(name, top_task, id, 2048, PRIO_TOP, core, &s_core[core].top_task);
        snprintf(name, sizeof(name), "mtim%d", core);
        spawn_pinned(name, timer_setup_task, id, 3072, PRIO_CTL, core, NULL);
        snprintf(name, sizeof(name), "mdrn%d", core);
        spawn_pinned(name, drain_task, id, 2560, PRIO_DRAIN, core, NULL);
        snprintf(name, sizeof(name), "mwrk%d", core);
        spawn_pinned(name, work_task, id, 2048, PRIO_APP, core, NULL);
    }
    if (s_gpio_pin >= 0)
        spawn_pinned("mgpiosu", gpio_setup_task, NULL, 3072, PRIO_CTL,
                     CONFIG_DUNEOS_MEASURE_GPIO_ISR_CORE, NULL);
    else
        klog_w(TAG, "no GPIO pin given (dbt flash kernel --measure-gpio N): GPIO latency not measured");

    xTaskCreate(control_task, "mctl", 6144, NULL, PRIO_CTL, NULL);
    vTaskDelete(NULL);
}

static void measure_register(void)
{
    klog_w(TAG, "MEASUREMENT BUILD: sampler, timers and run-time statistics are on; not a product image");
    if (xTaskCreate(measure_start_tasks, "mstart", 3072, NULL, PRIO_CTL, NULL) != pdPASS)
        klog_e(TAG, "cannot start the measurement");
}

DUNEOS_DRIVER_REGISTER(9, measure_register);

#endif /* CONFIG_DUNEOS_DIAG_MEASURE */
