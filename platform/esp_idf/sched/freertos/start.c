/*
 * start.c — from chip_start_s3.c, or ESP-IDF's cpu_start.c in its place, which leaves with .bss, the caches and the clocks ready, to the first task.
 * ESP-IDF collects its start functions with the linker, 45 in all, and runs those of the image by number. Here are the
 * ones this image needs, by name and in order.
 */
#include "rtos_internal.h"

#include "boot_guard.h"

#include "esp_heap_caps_init.h"
#include "esp_intr_alloc.h"
#include "esp_private/brownout.h"
#include "esp_private/cache_utils.h"
#include "esp_private/esp_flash_internal.h"
#include "esp_private/esp_int_wdt.h"
#include "esp_private/log_util.h"
#include "esp_private/spi_flash_os.h"
#include "esp_private/startup_internal.h"
#include "esp_rom_sys.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "esp_task.h"
#include "esp_timer.h"
#include "hal/crosscore_int_ll.h"
#include "hal/rtc_cntl_ll.h"
#include "hal/wdt_hal.h"
#include "soc/interrupts.h"
#include "soc/rtc.h"
#include "soc/rtc_cntl_reg.h"
#if CONFIG_SPIRAM
#include "esp_private/esp_psram_extram.h"
#include "esp_private/esp_psram_mspi.h"
#include "esp_psram.h"
#endif

/* Without a header for other components. */
void esp_libc_init(void);
void esp_libc_time_init(void);
void esp_libc_init_global_stdio(const char *console);
esp_err_t esp_vfs_null_register(void);
esp_err_t esp_stdio_register(void);
void esp_apb_backup_dma_lock_init(void);
int32_t psa_crypto_init(void) __attribute__((weak));      /* where the radio is */

extern volatile unsigned port_xSchedulerRunning[], port_uxCoreStartupDone[];

#if CONFIG_SPIRAM
static void psram_start(void)
{
    if (esp_psram_is_initialized()) {
        ESP_ERROR_CHECK(esp_psram_extram_add_to_heap_allocator());
#if CONFIG_SPIRAM_USE_MALLOC
        heap_caps_malloc_extmem_enable(CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL);
#endif
    }
    ESP_ERROR_CHECK(esp_psram_mspi_register_isr());
    ESP_ERROR_CHECK(esp_psram_mspi_mb_init());
}
#endif

static void flash_start(void)
{
    esp_flash_app_init();
    ESP_ERROR_CHECK(esp_flash_init_default_chip());
#if CONFIG_SPI_FLASH_BROWNOUT_RESET
    spi_flash_needs_reset_check();
#endif
    esp_log_util_set_cache_enabled_cb(spi_flash_cache_enabled);
}

/* The pads that woke the chip from a deep sleep are held until here. */
static void sleep_pads_start(void)
{
    if (esp_reset_reason() == ESP_RST_DEEPSLEEP && (rtc_cntl_ll_get_wakeup_enable() & (RTC_GPIO_TRIG_EN | RTC_EXT0_TRIG_EN | RTC_EXT1_TRIG_EN)) != 0u) {
        /* Bit n is GPIO n in both. The choice goes first: the wake status is then that of the pad that woke the chip. */
        const uint32_t pads = REG_GET_FIELD(RTC_CNTL_EXT_WAKEUP1_REG, RTC_CNTL_EXT_WAKEUP1_SEL);
        REG_SET_FIELD(RTC_CNTL_EXT_WAKEUP1_REG, RTC_CNTL_EXT_WAKEUP1_SEL, 0);
        REG_CLR_BIT(RTC_CNTL_PAD_HOLD_REG, pads);
    }
    esp_sleep_config_gpio_isolate();
    esp_sleep_enable_gpio_switch(true);
}

/* The bootloader left it on, for a start that never comes this far. */
static void bootloader_watchdog_stop(void)
{
    wdt_hal_context_t rtc = RWDT_HAL_CONTEXT_DEFAULT();
    wdt_hal_write_protect_disable(&rtc);
    wdt_hal_disable(&rtc);
    wdt_hal_write_protect_enable(&rtc);
}

static void IRAM_ATTR ipi_irq(void *arg)
{
    (void)arg;
    crosscore_int_ll_clear_interrupt(xPortGetCoreID());
    __asm__ volatile("memw");
#if CONFIG_DUNEOS_DIAG_OSAL_CONFORMANCE
    rtos_check_ipi_cleared(xPortGetCoreID());
#endif
    dsched_on_ipi();
}

/* On each core, before its first task. */
static void core_interrupts(void)
{
    esp_int_wdt_cpu_init();
    ESP_ERROR_CHECK(esp_intr_alloc(ETS_FROM_CPU_INTR0_SOURCE + xPortGetCoreID(), ESP_INTR_FLAG_LEVEL1 | ESP_INTR_FLAG_IRAM,
                                   ipi_irq, NULL, NULL));
}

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
    rtos_watchdog_start();
    app_main();
    osal_task_delete(NULL);
}

static volatile bool s_core1_go;

/* Core 0. The other one waits below, without reading the flash. */
void rtos_start_core(void)
{
#ifdef DUNEOS_SCHED_TRIAL_REGS
    chip_state_take();
#endif
#if !DUNEOS_OWN_CHIP_START
    boot_guard_first_lines();
    rtos_vectors_start();
#endif
    heap_caps_init();
    ESP_ERROR_CHECK(esp_timer_early_init());
    esp_libc_init();
#if CONFIG_SPIRAM
    psram_start();
#endif
    esp_brownout_init();
    esp_libc_time_init();
    ESP_ERROR_CHECK(esp_vfs_null_register());
    ESP_ERROR_CHECK(esp_stdio_register());
    esp_libc_init_global_stdio("/dev/console");
    flash_start();
    extern void __libc_init_array(void);
    __libc_init_array();         /* reads the reset cause, for the next line */
    boot_guard_start();
#if !DUNEOS_OWN_CHIP_START
    startup_resume_other_cores();      /* ESP-IDF's cpu_start.c holds core 1 until then */
#endif

    ESP_ERROR_CHECK(psa_crypto_init == NULL || psa_crypto_init() == 0 ? ESP_OK : ESP_FAIL);
    sleep_pads_start();
    esp_apb_backup_dma_lock_init();
    bootloader_watchdog_stop();

    esp_int_wdt_init();
    core_interrupts();
    rtos_ready();
    const osal_task_config_t cfg = { .name = "main", .func = main_task, .stack_size = ESP_TASK_MAIN_STACK,
                                     .priority = ESP_TASK_MAIN_PRIO, .core_id = ESP_TASK_MAIN_CORE };
    ESP_ERROR_CHECK(osal_task_create(&cfg, NULL) == 0 ? ESP_OK : ESP_ERR_NO_MEM);
    s_core1_go = true;
    rtos_start_core0();
}

/* Core 1. In internal RAM until core 0 has done with the flash. */
void IRAM_ATTR rtos_start_other_core(void)
{
    while (!s_core1_go || port_xSchedulerRunning[0] == 0u) {
    }
#if !DUNEOS_OWN_CHIP_START
    rtos_vectors_start();
#endif
    core_interrupts();
    rtos_start_core1();
}

#if !DUNEOS_OWN_CHIP_START
/* The names cpu_start.c calls, weak in ESP-IDF. */
void start_cpu0(void)
{
    rtos_start_core();
}

void IRAM_ATTR start_cpu_other_cores(void)
{
    rtos_start_other_core();
}
#endif
