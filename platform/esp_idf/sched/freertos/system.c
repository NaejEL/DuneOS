/*
 * system.c — the start of the application and what watches over it, in the place of what ESP-IDF builds on FreeRTOS:
 * freertos/app_startup.c, and in esp_system the inter-core interrupt, the tick and idle hooks, the task watchdog and
 * the restart. The chip's two watchdog timers are still driven by ESP-IDF's code.
 */
#include "rtos_internal.h"

#include "boot_guard.h"
#include "dsched_xtensa.h"

#include "esp32s3/rom/apb_backup_dma.h"
#include "esp_freertos_hooks.h"
#include "esp_heap_caps_init.h"
#include "esp_intr_alloc.h"
#include "esp_private/esp_int_wdt.h"
#include "esp_private/esp_task_wdt_impl.h"
#include "esp_private/system_internal.h"
#include "esp_system.h"
#include "esp_task.h"
#include "hal/crosscore_int_ll.h"
#include "soc/interrupts.h"
#if CONFIG_SPIRAM_MALLOC_RESERVE_INTERNAL
#include "esp_private/esp_psram_extram.h"
#include "esp_psram.h"
#endif

#if !CONFIG_ESP_INT_WDT || !CONFIG_ESP_TASK_WDT_INIT || !CONFIG_ESP_TASK_WDT_PANIC || !CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU0 || \
    !CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU1
#error "both watchdogs are part of this start: sdkconfig.defaults turns them on"
#endif

/* --- The pulse and its hooks ------------------------------------------------------------------ *
 * ESP-IDF's interrupt watchdog wants a call on each core every now and then, which it asks for as a tick hook. */

#define PULSE_HOOKS 2u

static esp_freertos_tick_cb_t s_pulse[portNUM_PROCESSORS][PULSE_HOOKS];

esp_err_t __wrap_esp_register_freertos_tick_hook_for_cpu(esp_freertos_tick_cb_t fn, UBaseType_t core)
{
    if (core >= portNUM_PROCESSORS) {
        return ESP_ERR_INVALID_ARG;
    }
    for (unsigned n = 0; n < PULSE_HOOKS; n++) {
        esp_freertos_tick_cb_t none = NULL;
        if (__atomic_compare_exchange_n(&s_pulse[core][n], &none, fn, false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
            return ESP_OK;
        }
    }
    return ESP_ERR_NO_MEM;
}

esp_err_t __wrap_esp_register_freertos_tick_hook(esp_freertos_tick_cb_t fn)
{
    return __wrap_esp_register_freertos_tick_hook_for_cpu(fn, xPortGetCoreID());
}

void IRAM_ATTR dsched_esp32s3_pulse(void)
{
    const unsigned c = xPortGetCoreID();
    for (unsigned n = 0; n < PULSE_HOOKS; n++) {
        if (s_pulse[c][n] != NULL) {
            s_pulse[c][n]();
        }
    }
}

/* --- Task watchdog --------------------------------------------------------------------------- *
 * It bites when the idle task of a core has not run for CONFIG_ESP_TASK_WDT_TIMEOUT_S. */

#define EVERY_CORE ((1u << portNUM_PROCESSORS) - 1u)

static twdt_ctx_t s_twdt;
static uint32_t s_idle_ran;      /* a bit for each core, since the last feed */
static uint32_t s_starved;
static osal_spinlock_t s_twdt_lock = OSAL_SPINLOCK_INIT;

void rtos_idle_ran(unsigned core)
{
    if (s_twdt == NULL || (__atomic_load_n(&s_idle_ran, __ATOMIC_RELAXED) & (1u << core)) != 0u) {
        return;
    }
    osal_critical_enter(&s_twdt_lock);
    s_idle_ran |= 1u << core;
    if (s_idle_ran == EVERY_CORE) {
        s_idle_ran = 0u;
        esp_task_wdt_impl_timer_feed(s_twdt);
    }
    osal_critical_exit(&s_twdt_lock);
}

/* The kernel's record of the bite asks for the names (osal_esp_idf.c). */
esp_err_t __wrap_esp_task_wdt_print_triggered_tasks(task_wdt_msg_handler say, void *opaque, int *cores)
{
    static const char *const names[] = { "IDLE0", "IDLE1" };
    for (unsigned c = 0; c < portNUM_PROCESSORS; c++) {
        if ((s_starved & (1u << c)) != 0u) {
            say(opaque, "\n - ");
            say(opaque, names[c]);
        }
    }
    if (cores != NULL) {
        *cores = (int)s_starved;
    }
    return ESP_OK;
}

static void twdt_irq(void *arg)
{
    (void)arg;
    esp_task_wdt_impl_timeout_triggered(s_twdt);
    s_starved = EVERY_CORE & ~s_idle_ran;
    esp_task_wdt_isr_user_handler();
    esp_reset_reason_set_hint(ESP_RST_TASK_WDT);
    esp_system_abort("task watchdog");
}

static void twdt_start(void)
{
    const esp_task_wdt_config_t config = { .timeout_ms = CONFIG_ESP_TASK_WDT_TIMEOUT_S * 1000 };
    twdt_ctx_t t = NULL;
    ESP_ERROR_CHECK(esp_task_wdt_impl_timer_allocate(&config, twdt_irq, &t));
    ESP_ERROR_CHECK(esp_task_wdt_impl_timer_restart(t));
    s_twdt = t;
}

/* --- Restart --------------------------------------------------------------------------------- */

#define SHUTDOWN_CALLS 5u

static shutdown_handler_t s_shutdown[SHUTDOWN_CALLS];

esp_err_t __wrap_esp_register_shutdown_handler(shutdown_handler_t fn)
{
    for (unsigned n = 0; n < SHUTDOWN_CALLS; n++) {
        if (s_shutdown[n] == fn) {
            return ESP_ERR_INVALID_STATE;
        }
        if (s_shutdown[n] == NULL) {
            s_shutdown[n] = fn;
            return ESP_OK;
        }
    }
    return ESP_ERR_NO_MEM;
}

void __wrap_esp_restart(void)
{
    for (unsigned n = SHUTDOWN_CALLS; n-- > 0u;) {
        if (s_shutdown[n] != NULL) {
            s_shutdown[n]();
        }
    }
    dsched_xtensa_hold();
    esp_restart_noos();
}

/* --- The ROM's copy of registers for the radio, which wants a lock ------------------------------ */

static osal_spinlock_t s_apb_lock = OSAL_SPINLOCK_INIT;

static void IRAM_ATTR apb_take(void) { osal_critical_enter(&s_apb_lock); }
static void IRAM_ATTR apb_give(void) { osal_critical_exit(&s_apb_lock); }

void __wrap_esp_apb_backup_dma_lock_init(void)
{
    ets_apb_backup_init_lock_func(apb_take, apb_give);
}

/* --- Start ----------------------------------------------------------------------------------- */

static void IRAM_ATTR ipi_irq(void *arg)
{
    (void)arg;
    crosscore_int_ll_clear_interrupt(xPortGetCoreID());
    __asm__ volatile("memw");
    dsched_on_ipi();
}

/* On each core, before its first task. */
static void core_interrupts(void)
{
    esp_int_wdt_cpu_init();
    ESP_ERROR_CHECK(esp_intr_alloc(ETS_FROM_CPU_INTR0_SOURCE + xPortGetCoreID(), ESP_INTR_FLAG_LEVEL1 | ESP_INTR_FLAG_IRAM,
                                   ipi_irq, NULL, NULL));
}

extern volatile unsigned port_xSchedulerRunning[], port_uxCoreStartupDone[];

static void main_task(void *arg)
{
    extern void app_main(void);
    (void)arg;
    /* The stacks the two cores started on become heap once both have left them. */
    while (port_uxCoreStartupDone[0] == 0u || port_uxCoreStartupDone[1] == 0u) {
        osal_delay_ms(1);
    }
    heap_caps_enable_nonos_stack_heaps();
#if CONFIG_SPIRAM_MALLOC_RESERVE_INTERNAL
    if (esp_psram_is_initialized()) {
        ESP_ERROR_CHECK(esp_psram_extram_reserve_dma_pool(CONFIG_SPIRAM_MALLOC_RESERVE_INTERNAL));
    }
#endif
    twdt_start();
    app_main();
    osal_task_delete(NULL);
}

/* ESP-IDF's start-up code ends here on core 0, and in the next one on core 1. */
void esp_startup_start_app(void)
{
    esp_int_wdt_init();
    core_interrupts();
    rtos_ready();
    const osal_task_config_t cfg = { .name = "main", .func = main_task, .stack_size = ESP_TASK_MAIN_STACK,
                                     .priority = ESP_TASK_MAIN_PRIO, .core_id = ESP_TASK_MAIN_CORE };
    ESP_ERROR_CHECK(osal_task_create(&cfg, NULL) == 0 ? ESP_OK : ESP_ERR_NO_MEM);
    rtos_start_core0();
}

void esp_startup_start_app_other_cores(void)
{
    while (port_xSchedulerRunning[0] == 0u) {
    }
    core_interrupts();
    rtos_start_core1();
}
