#include "wifi_blob.h"

#include <sys/time.h>

#include "duneos/osal.h"
#include "ll_idf.h"

#include "esp_cpu.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_phy_init.h"
#include "esp_private/esp_clk.h"
#include "esp_private/phy.h"
#include "esp_private/wifi.h"
#include "esp_private/wifi_os_adapter.h"
#include "esp_random.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "nvs.h"
#include "rom/ets_sys.h"
#include "sdkconfig.h"
#include "soc/rtc.h"
#include "soc/system_reg.h"
#include "xt_instr_macros.h"
#include "xtensa/config/xt_specreg.h"
#include "xtensa/corebits.h"
#include "xtensa_api.h"

_Static_assert(ESP_WIFI_OS_ADAPTER_VERSION == 0x00000009,
               "the WiFi blob's OS adapter changed: compare wifi_osi_funcs_t and esp_wifi/esp32s3/esp_adapter.c");
_Static_assert(sizeof(wifi_osi_funcs_t) == 120 * sizeof(void *), "wifi_osi_funcs_t gained or lost a member");
_Static_assert(sizeof(wb_timer_t) == sizeof(ETSTimer) &&
               offsetof(wb_timer_t, expire) == offsetof(ETSTimer, timer_expire) &&
               offsetof(wb_timer_t, arg) == offsetof(ETSTimer, timer_arg), "ETSTimer changed");
_Static_assert(offsetof(wifi_static_queue_t, handle) == 0, "the blob reads the queue handle first");

#if CONFIG_ESP_COEX_SW_COEXIST_ENABLE || CONFIG_ESP_COEX_EXTERNAL_COEXIST_ENABLE || CONFIG_ESP_COEX_POWER_MANAGEMENT
#error "coexistence is on: wifi_blob_osi.c answers the _coex_* members as for a radio WiFi has to itself"
#endif
#if CONFIG_PM_ENABLE || CONFIG_ESP_PHY_MAC_BB_PD
#error "power management is on: the _wifi_pm_sleep_lock_* and _wifi_rtc_*_iso members do nothing yet"
#endif

/* --- Interrupts ------------------------------------------------------------- */

/* The blob owns one CPU interrupt line that ESP-IDF's allocator keeps reserved for it. */
static void set_intr(int32_t core, uint32_t source, uint32_t line, int32_t priority)
{
    (void)priority;
    esp_rom_route_intr_matrix(core, source, line);
}

static void clear_intr(uint32_t source, uint32_t line)
{
    (void)source;
    (void)line;
}

static void set_isr(int32_t line, void *handler, void *arg)
{
    xt_set_interrupt_handler(line, (xt_handler)handler, arg);
}

/* True under a raised interrupt level as well: the caller asks whether it may block. */
static bool is_from_isr(void)
{
    uint32_t ps;
    RSR(XT_REG_PS, ps);
    return (ps & PS_INTLEVEL_MASK) != 0;
}

/* --- Radio, clocks, identity ------------------------------------------------ */

static bool env_is_chip(void)
{
    return true;
}

static void phy_on(void)
{
    esp_phy_enable(PHY_MODEM_WIFI);
    phy_wifi_enable_set(1);
}

static void phy_off(void)
{
    phy_wifi_enable_set(0);
    esp_phy_disable(PHY_MODEM_WIFI);
}

static void reset_mac(void)
{
    periph_module_reset(PERIPH_WIFI_MODULE);
}

/* The period of the low-power clock in µs, with the 12 fraction bits the radio wants. */
static uint32_t slow_clock_period(void)
{
    const unsigned drop = RTC_CLK_CAL_FRACT - SOC_WIFI_LIGHT_SLEEP_CLK_WIDTH;
    if (GET_PERI_REG_MASK(SYSTEM_BT_LPCK_DIV_FRAC_REG, SYSTEM_LPCLK_SEL_XTAL))
        return (1u << RTC_CLK_CAL_FRACT) >> drop;
    return esp_clk_slowclk_cal_get() >> drop;
}

static int read_mac(uint8_t *mac, unsigned int type)
{
    return esp_read_mac(mac, (esp_mac_type_t)type);
}

static int get_random(uint8_t *buf, size_t len)
{
    esp_fill_random(buf, len);
    return 0;
}

static unsigned long random_word(void)
{
    return esp_random();
}

static int get_time(void *out)
{
    return gettimeofday(out, NULL);
}

/* --- Coexistence: WiFi has the radio to itself ------------------------------- */

static void     nothing(void)                                             { }
static int      coex_ok(void)                                             { return 0; }
static uint32_t coex_none(void)                                           { return 0; }
static uint8_t  coex_no_period(void)                                      { return 0; }
static uint8_t  coex_one_period(void)                                     { return 1; }
static void    *coex_no_phase(void)                                       { return NULL; }
static void    *coex_no_phase_at(int index)                               { (void)index; return NULL; }
static void     coex_condition(uint32_t type, bool dissatisfied)          { (void)type; (void)dissatisfied; }
static void     coex_bits(uint32_t type, uint32_t status)                 { (void)type; (void)status; }
static int      coex_interval(uint32_t interval)                          { (void)interval; return 0; }
static int      coex_period(uint8_t period)                               { (void)period; return 0; }
static int      coex_release(uint32_t event)                              { (void)event; return 0; }
static int      coex_channel(uint8_t primary, uint8_t secondary)          { (void)primary; (void)secondary; return 0; }
static int      coex_duration(uint32_t event, uint32_t *duration)         { (void)event; (void)duration; return 0; }
static int      coex_pti(uint32_t event, uint8_t *pti)                    { (void)event; (void)pti; return 0; }
static int      coex_schedule_cb(int type, int (*cb)(int))                { (void)type; (void)cb; return 0; }
static int      coex_start_cb(int (*cb)(void))                            { (void)cb; return 0; }
static int      coex_request(uint32_t event, uint32_t latency, uint32_t duration)
{
    (void)event; (void)latency; (void)duration;
    return 0;
}

/* Not const: the interrupt reads it while the flash cache is off. */
wifi_osi_funcs_t g_wifi_osi_funcs = {
    ._version                               = ESP_WIFI_OS_ADAPTER_VERSION,
    ._env_is_chip                           = env_is_chip,
    ._set_intr                              = set_intr,
    ._clear_intr                            = clear_intr,
    ._set_isr                               = set_isr,
    ._ints_on                               = esp_cpu_intr_enable,
    ._ints_off                              = esp_cpu_intr_disable,
    ._is_from_isr                           = is_from_isr,
    ._spin_lock_create                      = wb_lock_create,
    ._spin_lock_delete                      = osal_mem_free,
    ._wifi_int_disable                      = wb_int_disable,
    ._wifi_int_restore                      = wb_int_restore,
    ._task_yield_from_isr                   = wb_yield_from_isr,
    ._semphr_create                         = wb_sem_create,
    ._semphr_delete                         = wb_sem_delete,
    ._semphr_take                           = wb_sem_take,
    ._semphr_give                           = wb_sem_give,
    ._wifi_thread_semphr_get                = osal_task_sem,
    ._mutex_create                          = wb_mutex_create,
    ._recursive_mutex_create                = wb_mutex_create,
    ._mutex_delete                          = wb_mutex_delete,
    ._mutex_lock                            = wb_mutex_lock,
    ._mutex_unlock                          = wb_mutex_unlock,
    ._queue_create                          = wb_queue_create,
    ._queue_delete                          = osal_queue_destroy,
    ._queue_send                            = wb_queue_send,
    ._queue_send_from_isr                   = wb_queue_send_from_isr,
    ._queue_send_to_back                    = wb_queue_send,
    ._queue_send_to_front                   = wb_queue_send_front,
    ._queue_recv                            = wb_queue_recv,
    ._queue_msg_waiting                     = osal_queue_count,
    ._event_group_create                    = osal_evgrp_create,
    ._event_group_delete                    = osal_evgrp_destroy,
    ._event_group_set_bits                  = wb_evgrp_set,
    ._event_group_clear_bits                = wb_evgrp_clear,
    ._event_group_wait_bits                 = wb_evgrp_wait,
    ._task_create_pinned_to_core            = wb_task_create_on,
    ._task_create                           = wb_task_create,
    ._task_delete                           = osal_task_delete,
    ._task_delay                            = wb_task_delay,
    ._task_ms_to_tick                       = wb_ms_to_ticks,
    ._task_get_current_task                 = wb_task_current,
    ._task_get_max_priority                 = wb_priorities,
    ._malloc                                = wb_malloc,
    ._free                                  = osal_mem_free,
    ._event_post                            = (int32_t (*)(const char *, int32_t, void *, size_t, uint32_t))esp_event_post,
    ._get_free_heap_size                    = wb_free_internal,
    ._rand                                  = esp_random,
    ._dport_access_stall_other_cpu_start_wrap = nothing,
    ._dport_access_stall_other_cpu_end_wrap = nothing,
    ._wifi_pm_sleep_lock_acquire            = nothing,
    ._wifi_pm_sleep_lock_release            = nothing,
    ._phy_disable                           = phy_off,
    ._phy_enable                            = phy_on,
    ._phy_update_country_info               = esp_phy_update_country_info,
    ._read_mac                              = read_mac,
    ._timer_arm                             = wb_timer_arm,
    ._timer_disarm                          = wb_timer_disarm,
    ._timer_done                            = wb_timer_done,
    ._timer_setfn                           = wb_timer_setfn,
    ._timer_arm_us                          = wb_timer_arm_us,
    ._wifi_reset_mac                        = reset_mac,
    ._wifi_clock_enable                     = wifi_module_enable,
    ._wifi_clock_disable                    = wifi_module_disable,
    ._wifi_rtc_enable_iso                   = nothing,
    ._wifi_rtc_disable_iso                  = nothing,
    ._esp_timer_get_time                    = esp_timer_get_time,
    ._nvs_set_i8                            = nvs_set_i8,
    ._nvs_get_i8                            = nvs_get_i8,
    ._nvs_set_u8                            = nvs_set_u8,
    ._nvs_get_u8                            = nvs_get_u8,
    ._nvs_set_u16                           = nvs_set_u16,
    ._nvs_get_u16                           = nvs_get_u16,
    ._nvs_open                              = nvs_open,
    ._nvs_close                             = nvs_close,
    ._nvs_commit                            = nvs_commit,
    ._nvs_set_blob                          = nvs_set_blob,
    ._nvs_get_blob                          = nvs_get_blob,
    ._nvs_erase_key                         = nvs_erase_key,
    ._get_random                            = get_random,
    ._get_time                              = get_time,
    ._random                                = random_word,
    ._slowclk_cal_get                       = slow_clock_period,
    ._log_write                             = esp_log_write,
    ._log_writev                            = esp_log_writev,
    ._log_timestamp                         = esp_log_timestamp,
    ._malloc_internal                       = wb_dma_malloc,
    ._realloc_internal                      = wb_dma_realloc,
    ._calloc_internal                       = wb_dma_calloc,
    ._zalloc_internal                       = wb_dma_zalloc,
    ._wifi_malloc                           = wb_malloc,
    ._wifi_realloc                          = wb_realloc,
    ._wifi_calloc                           = wb_calloc,
    ._wifi_zalloc                           = wb_zalloc,
    ._wifi_create_queue                     = wb_wifi_queue_create,
    ._wifi_delete_queue                     = wb_wifi_queue_delete,
    ._coex_init                             = coex_ok,
    ._coex_deinit                           = nothing,
    ._coex_enable                           = coex_ok,
    ._coex_disable                          = nothing,
    ._coex_status_get                       = coex_none,
    ._coex_condition_set                    = coex_condition,
    ._coex_wifi_request                     = coex_request,
    ._coex_wifi_release                     = coex_release,
    ._coex_wifi_channel_set                 = coex_channel,
    ._coex_event_duration_get               = coex_duration,
    ._coex_pti_get                          = coex_pti,
    ._coex_schm_status_bit_clear            = coex_bits,
    ._coex_schm_status_bit_set              = coex_bits,
    ._coex_schm_interval_set                = coex_interval,
    ._coex_schm_interval_get                = coex_none,
    ._coex_schm_curr_period_get             = coex_no_period,
    ._coex_schm_curr_phase_get              = coex_no_phase,
    ._coex_schm_process_restart             = coex_ok,
    ._coex_schm_register_cb                 = coex_schedule_cb,
    ._coex_register_start_cb                = coex_start_cb,
    ._coex_schm_flexible_period_set         = coex_period,
    ._coex_schm_flexible_period_get         = coex_one_period,
    ._coex_schm_get_phase_by_idx            = coex_no_phase_at,
    ._magic                                 = ESP_WIFI_OS_ADAPTER_MAGIC,
};
