/*
 * MEASURE-01 measurement build — compiled only with CONFIG_DUNEOS_DIAG_MEASURE (sdkconfig.measure,
 * reached through `dbt flash kernel --measure`, in build-<board>.measure/). Never a shipped
 * configuration. specs/SPEC-measure-01.md has the criteria, project/latency-ledger.md the
 * procedure and the results.
 *
 * What runs, per core:
 *   - a level-5 sampler (measure_hi5.S, Xtensa) stamps the interrupted PS and PC every period; a
 *     task drains the ring into two run trackers (interrupts masked at level 1+, and 3+);
 *   - a general-purpose timer interrupt wakes the highest-priority task: its lateness and the
 *     wake-up delay go into histograms; a GPIO interrupt does the same when a pin is given;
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

#if !configGENERATE_RUN_TIME_STATS || !configUSE_TRACE_FACILITY
#error "the measurement build needs FreeRTOS run-time statistics (sdkconfig.measure)"
#endif

#define TAG "meas"

#define CTL_PATH        "/tmp/measure.ctl"
#define REPORT_PATH     AMBIENT_STATE_DIR "/measure"
#define CENSUS_PATH     AMBIENT_STATE_DIR "/measure_census"
#define SETTLE_MS       3000
#define CTL_POLL_MS     250
#define TOP_RANKS       3u
#define NCORES          SOC_CPU_CORES_NUM

#define PROBE_TICKS_PER_US 10u  /* the probe timer counts 100 ns */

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
} measure_hi5_ctx_t;

_Static_assert(offsetof(measure_hi5_ctx_t, head) == 16, "measure_hi5.S offsets");
_Static_assert(offsetof(measure_hi5_ctx_t, ring) == 20, "measure_hi5.S offsets");
_Static_assert(offsetof(measure_hi5_ctx_t, mask) == 24, "measure_hi5.S offsets");
_Static_assert(offsetof(measure_hi5_ctx_t, period) == 28, "measure_hi5.S offsets");

#if CONFIG_IDF_TARGET_ARCH_XTENSA
DRAM_ATTR measure_hi5_ctx_t measure_hi5_ctx0;
DRAM_ATTR measure_hi5_ctx_t measure_hi5_ctx1;
static DRAM_ATTR uint32_t s_ring[NCORES][RING_SLOTS * 2u];
#define HAVE_SAMPLER 1
#else
#define HAVE_SAMPLER 0
#endif

typedef struct {
    measure_hist_t timer_task;
    measure_hist_t timer_isr;
    measure_hist_t gpio_task;
    measure_hist_t gpio_isr;
    measure_irq_t  irq[2];
    uint32_t       tail;
    uint32_t       dropped;
    uint64_t       work_elapsed_cycles;
    uint64_t       work_probes;
    uint32_t       work_min_cycles;
    TaskHandle_t   top_task;
    volatile uint32_t t_isr;
    volatile uint32_t gpio_t_isr;
    volatile uint32_t late_ticks;
    volatile bool  skip_event;      /* the timer event came during a report: not counted */
    volatile bool  flush_pending;   /* discard the samples taken while a report ran */
    gptimer_handle_t timer;
    uint64_t       idle_base_us;
    uint64_t       wall_base_us;
} core_state_t;

static core_state_t s_core[NCORES];
static uint32_t s_mhz;
static uint32_t s_run;
static uint64_t s_wall_base_us;
static volatile uint32_t s_gpio_t_set;
static volatile int s_gpio_target;
static volatile int s_gpio_isr_core = -1;
static volatile uint32_t s_gpio_events;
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

#define FLASH_WINDOWS 32u

static DRAM_ATTR flash_window_t s_win[FLASH_WINDOWS];
static DRAM_ATTR volatile uint32_t s_win_head;
static DRAM_ATTR volatile uint8_t s_flash_kind;
static DRAM_ATTR uint32_t s_flash_t0, s_flash_t1;
static uint32_t s_win_tail;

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
    if (head - s_win_tail > FLASH_WINDOWS) s_win_tail = head - FLASH_WINDOWS;

    while (s_win_tail != head) {
        flash_window_t w = s_win[s_win_tail % FLASH_WINDOWS];
        s_win_tail++;
        if (w.kind >= FLASH_KINDS) continue;

        osal_critical_enter(&s_flash_lock);
        flash_stats_t *f = &s_flash[w.kind];
        measure_hist_add(&f->caller_stop, units_from_cycles(w.caller_cycles));
        measure_hist_add(&f->cache_off, units_from_cycles(w.cache_off_cycles));
        f->stops++;
        f->stop_total_us += (uint64_t)w.caller_cycles / (s_mhz ? s_mhz : 1u);
        osal_critical_exit(&s_flash_lock);
    }
}

/* ---- timer interrupt to the top task --------------------------------------------------------- */

static bool IRAM_ATTR on_timer_alarm(gptimer_handle_t timer, const gptimer_alarm_event_data_t *e,
                                     void *ctx)
{
    (void)timer;
    core_state_t *c = ctx;
    c->t_isr = cycles();
    c->late_ticks = (uint32_t)e->count_value;
    c->skip_event = s_reporting;

    BaseType_t woken = pdFALSE;
    vTaskNotifyGiveFromISR(c->top_task, &woken);
    return woken == pdTRUE;
}

static void IRAM_ATTR gpio_isr(void *arg)
{
    (void)arg;
    uint32_t now = cycles();
    s_gpio_isr_core = (int)esp_cpu_get_core_id();
    int target = s_gpio_target;
    if (target < 0 || target >= NCORES || !s_gpio_waiter[target]) return;

    s_core[target].gpio_t_isr = now;
    BaseType_t woken = pdFALSE;
    vTaskNotifyGiveFromISR(s_gpio_waiter[target], &woken);
    if (woken) portYIELD_FROM_ISR();
}

static void top_task(void *arg)
{
    int core = (int)(intptr_t)arg;
    core_state_t *c = &s_core[core];

    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        uint32_t t1 = cycles();
        uint32_t wake_units = units_from_cycles(t1 - c->t_isr);
        uint32_t late_units = (c->late_ticks * MEASURE_UNITS_PER_US) / PROBE_TICKS_PER_US;
        if (c->skip_event) continue;
        measure_hist_add(&c->timer_isr, late_units);
        measure_hist_add(&c->timer_task, late_units + wake_units);
    }
}

static void gpio_task(void *arg)
{
    int core = (int)(intptr_t)arg;
    core_state_t *c = &s_core[core];

    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        uint32_t t1 = cycles();
        measure_hist_add(&c->gpio_task, units_from_cycles(t1 - s_gpio_t_set));
        measure_hist_add(&c->gpio_isr, units_from_cycles(c->gpio_t_isr - s_gpio_t_set));
    }
}

/* A low-priority generator on the pin's core: one edge per timer period, to alternate cores. */
static void gpio_stimulus_task(void *arg)
{
    (void)arg;
    int next = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(2));
        s_gpio_target = next;
        next = (next + 1) % NCORES;
        s_gpio_t_set = cycles();
        gpio_set_level((gpio_num_t)s_gpio_pin, 1);
        s_gpio_events++;
        vTaskDelay(1);
        gpio_set_level((gpio_num_t)s_gpio_pin, 0);
    }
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
    esp_err_t err = gpio_config(&io);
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
 * elapsed cycles against the cheapest one seen (the uncontended cost) are the share of a core an
 * app that starts computing gets. It is a probe, not a load: the duty cycle is 1 in 20. */
static volatile uint32_t s_work_sink; /* the result is observable, so the compiler cannot drop the loop */

static void work_task(void *arg)
{
    int core = (int)(intptr_t)arg;
    core_state_t *c = &s_core[core];
    uint32_t sink = 1;
    TickType_t last = xTaskGetTickCount();

    for (;;) {
        vTaskDelayUntil(&last, pdMS_TO_TICKS(WORK_PROBE_PERIOD_MS));
        uint32_t t0 = cycles();
        sink = fixed_work(sink);
        s_work_sink = sink;
        uint32_t d = cycles() - t0;
        if (c->work_min_cycles == 0 || d < c->work_min_cycles) c->work_min_cycles = d;
        c->work_elapsed_cycles += d;
        c->work_probes++;
    }
}

/* ---- the sampler's drain ---------------------------------------------------------------------- */

#if HAVE_SAMPLER
static measure_hi5_ctx_t *ctx_of(int core)
{
    return core == 0 ? &measure_hi5_ctx0 : &measure_hi5_ctx1;
}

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
#if HAVE_SAMPLER
    sampler_arm(core);
#else
    (void)core;
#endif
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(5));
#if HAVE_SAMPLER
        sampler_drain(core);
#endif
    }
}

static void timer_setup_task(void *arg)
{
    int core = (int)(intptr_t)arg;
    core_state_t *c = &s_core[core];

    gptimer_config_t cfg = {
        .clk_src = GPTIMER_CLK_SRC_DEFAULT,
        .direction = GPTIMER_COUNT_UP,
        .resolution_hz = (PROBE_TICKS_PER_US * 1000000u),
        .intr_priority = CONFIG_DUNEOS_MEASURE_TIMER_LEVEL,
    };
    gptimer_alarm_config_t alarm = {
        .alarm_count = (uint64_t)CONFIG_DUNEOS_MEASURE_TIMER_PERIOD_US * PROBE_TICKS_PER_US,
        .reload_count = 0,
        .flags.auto_reload_on_alarm = true,
    };
    gptimer_event_callbacks_t cbs = { .on_alarm = on_timer_alarm };

    esp_err_t err = gptimer_new_timer(&cfg, &c->timer);
    if (err == ESP_OK) err = gptimer_register_event_callbacks(c->timer, &cbs, c);
    if (err == ESP_OK) err = gptimer_enable(c->timer);
    if (err == ESP_OK) err = gptimer_set_alarm_action(c->timer, &alarm);
    if (err == ESP_OK) err = gptimer_start(c->timer);
    if (err != ESP_OK) klog_e(TAG, "core %d: timer latency not measured (%d)", core, (int)err);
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
    char *buf;
    size_t cap;
    size_t len;
} text_t;

static void add_line(text_t *t, const char *line, int n)
{
    if (n <= 0) return;
    klog_i(TAG, "%s", line);
    if (t->len + (size_t)n + 1u >= t->cap) return;
    memcpy(t->buf + t->len, line, (size_t)n);
    t->buf[t->len + (size_t)n] = '\n';
    t->len += (size_t)n + 1u;
}

static void add_hist(text_t *t, const char *name, int core, const measure_hist_t *h)
{
    if (h->n == 0) return;
    char line[200];
    add_line(t, line, measure_fmt_hist(line, sizeof(line), name, core, h));
}

static int write_file(const char *path, const text_t *t)
{
    mkdir(AMBIENT_STATE_DIR, 0755);
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        klog_w(TAG, "cannot write %s: %s", path, strerror(errno));
        return -errno;
    }
    ssize_t w = write(fd, t->buf, t->len);
    close(fd);
    if (w != (ssize_t)t->len) {
        klog_w(TAG, "short write to %s (%d of %u)", path, (int)w, (unsigned)t->len);
        return -ENOSPC;
    }
    return 0;
}

static void report_window(bool open)
{
    s_reporting = open;
    if (!open)
        for (int core = 0; core < NCORES; core++) s_core[core].flush_pending = true;
}

static void report(void)
{
    report_window(true);
    flash_drain();
    s_mhz = (uint32_t)(esp_clk_cpu_freq() / 1000000);

    text_t t = { .cap = 6144 };
    t.buf = malloc(t.cap);
    if (!t.buf) {
        klog_e(TAG, "no memory for the report");
        report_window(false);
        return;
    }
    char line[256];
    uint64_t now_us = (uint64_t)esp_timer_get_time();
    uint64_t wall_us = now_us - s_wall_base_us;

    add_line(&t, line, measure_fmt_begin(line, sizeof(line), s_run, DUNEOS_BOARD_NAME, s_mhz,
                                         NCORES, (uint32_t)(now_us / 1000000u),
                                         HAVE_SAMPLER ? SAMPLER_PERIOD_US : 0));
    add_line(&t, line, snprintf(line, sizeof(line),
        "measure: config timer_level=%d timer_period_us=%d gpio_pin=%d gpio_isr_core=%d "
        "gpio_events=%u run_time_stats=1 sampler=%s ring_slots=%u",
        CONFIG_DUNEOS_MEASURE_TIMER_LEVEL, CONFIG_DUNEOS_MEASURE_TIMER_PERIOD_US, s_gpio_pin,
        s_gpio_isr_core, (unsigned)s_gpio_events, HAVE_SAMPLER ? "level5" : "none",
        HAVE_SAMPLER ? (unsigned)RING_SLOTS : 0u));

    for (int core = 0; core < NCORES; core++) {
        core_state_t *c = &s_core[core];
        add_hist(&t, "timer_task", core, &c->timer_task);
        add_hist(&t, "timer_isr", core, &c->timer_isr);
        add_hist(&t, "gpio_task", core, &c->gpio_task);
        add_hist(&t, "gpio_isr", core, &c->gpio_isr);

        for (int k = 0; k < 2 && HAVE_SAMPLER; k++) {
            add_line(&t, line, measure_fmt_irq(line, sizeof(line), core, &c->irq[k], c->timer_isr.max));
            for (uint32_t r = 1; r <= TOP_RANKS; r++) {
                if (c->irq[k].top[r - 1u].len_cycles == 0) break;
                add_line(&t, line, measure_fmt_irq_top(line, sizeof(line), core, &c->irq[k], r));
            }
        }
        if (HAVE_SAMPLER)
            add_line(&t, line, snprintf(line, sizeof(line),
                "measure: sampler core=%d dropped=%u samples_head=%u", core,
                (unsigned)c->dropped,
#if HAVE_SAMPLER
                (unsigned)ctx_of(core)->head
#else
                0u
#endif
                ));

        char idle_name[8];
        snprintf(idle_name, sizeof(idle_name), NCORES > 1 ? "IDLE%d" : "IDLE", core);
        uint64_t idle_us = run_time_of(idle_name) - c->idle_base_us;
        add_line(&t, line, measure_fmt_cpu(line, sizeof(line), core, wall_us, idle_us));
        add_line(&t, line, measure_fmt_work(line, sizeof(line), core,
                                            c->work_probes * (uint64_t)c->work_min_cycles,
                                            c->work_elapsed_cycles / (s_mhz ? s_mhz : 1u),
                                            c->work_probes, s_mhz));
    }

    static const char *const op_name[FLASH_KINDS] = { "other", "write", "erase" };
    for (int k = FLASH_OTHER; k < FLASH_KINDS; k++) {
        flash_stats_t *f = &s_flash[k];
        if (f->count == 0 && f->stops == 0) continue;
        add_line(&t, line, measure_fmt_flash(line, sizeof(line), op_name[k], f->count,
                                             f->bytes_max, f->bytes_total, f->stops,
                                             f->stop_total_us));
        char nm[40];
        snprintf(nm, sizeof(nm), "flash_%s_op", op_name[k]);
        add_hist(&t, nm, -1, &f->op);
        snprintf(nm, sizeof(nm), "flash_%s_stop", op_name[k]);
        add_hist(&t, nm, -1, &f->caller_stop);
        snprintf(nm, sizeof(nm), "flash_%s_cache_off", op_name[k]);
        add_hist(&t, nm, -1, &f->cache_off);
    }
    add_line(&t, line, measure_fmt_end(line, sizeof(line)));

    write_file(REPORT_PATH, &t);
    free(t.buf);
    report_window(false);
}

static void census(void)
{
    report_window(true);
    text_t t = { .cap = 5120 };
    t.buf = malloc(t.cap);
    if (!t.buf) {
        report_window(false);
        return;
    }
    char line[256];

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
    write_file(CENSUS_PATH, &t);
    free(t.buf);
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
        measure_hist_reset(&c->timer_task);
        measure_hist_reset(&c->timer_isr);
        measure_hist_reset(&c->gpio_task);
        measure_hist_reset(&c->gpio_isr);
        measure_irq_reset(&c->irq[0]);
        measure_irq_reset(&c->irq[1]);
        c->dropped = 0;
        c->work_elapsed_cycles = 0;
        c->work_probes = 0;
        char idle_name[8];
        snprintf(idle_name, sizeof(idle_name), NCORES > 1 ? "IDLE%d" : "IDLE", core);
        c->idle_base_us = run_time_of(idle_name);
    }
    s_gpio_events = 0;
    osal_critical_enter(&s_flash_lock);
    memset(s_flash, 0, sizeof(s_flash));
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
            else if (strcmp(word, "dump") == 0) { report(); since_dump_ms = 0; }
            else if (strcmp(word, "census") == 0) census();
            else klog_w(TAG, "unknown control word '%s'", word);
        }
#if CONFIG_DUNEOS_MEASURE_DUMP_S > 0
        if (since_dump_ms >= CONFIG_DUNEOS_MEASURE_DUMP_S * 1000u) {
            report();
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
