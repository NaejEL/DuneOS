#pragma once

/*
 * The thin layer under every HAL file written on ESP-IDF's hal/<x>_ll.h (ADR 085).
 *
 * It owns two things. The version guard: the LL headers (hal/<x>_ll.h) are not a public interface and change
 * between minor releases, so a bump is a build error that says what to re-read. And the calls
 * for the resources the ESP-IDF code still in the image shares with DuneOS: the clock and reset
 * gate lock, the clock tree, the pad reservation. A HAL file never takes them by name (the
 * confinement test, tools/dbt/tests/test_hal_ll_confinement.py, fails it): a second lock would
 * lose a clock-gate update of WiFi or of another driver.
 *
 * No power-management lock is held here. When light sleep arrives, the file that needs one adds
 * it (ADR 085).
 */

#include "esp_idf_version.h"

#if ESP_IDF_VERSION != ESP_IDF_VERSION_VAL(6, 1, 1)
#error "The HAL files on hal/*_ll.h are verified against ESP-IDF 6.1.1 only. Before raising this, re-read, in components/, esp_hal_<x>/<chip>/include/hal/<x>_ll.h for every function listed in project/hal-ll-surface.yaml (6.1 removed and re-typed several LEDC and ADC ones), esp_hw_support/include/esp_private/periph_ctrl.h (PERIPH_RCC_ATOMIC and __DECLARE_RCC_ATOMIC_ENV), esp_private/esp_clk_tree_common.h, esp_private/gpio.h and esp_private/esp_gpio_reserve.h, and the driver the file replaces (esp_driver_<x>/src), then compare the register read-back of the probe build on every board and update this guard and the surface list."
#endif

#include <stdbool.h>
#include <stdint.h>

#include "duneos/klog.h"
#include "duneos/osal.h"
#include "esp_clk_tree.h"
#include "esp_intr_alloc.h"
#include "esp_private/esp_clk_tree_common.h"
#include "esp_private/esp_gpio_reserve.h"
#include "esp_private/gpio.h"
#include "esp_private/io_mux.h"
#include "esp_private/periph_ctrl.h"
#include "ll_pad.h"

/* A few registers are plain members of ESP-IDF's structs (the EMAC's ring addresses, poll demands
 * and low address word): without this the compiler may move the write past the one that starts the
 * DMA, and at -O2 it does. tools/dbt/tests/test_hal_ll_guard.py lists the LL calls concerned. */
#define LL_PLAIN_REG(write)                         \
    do {                                            \
        __atomic_thread_fence(__ATOMIC_SEQ_CST);    \
        write;                                      \
        __atomic_thread_fence(__ATOMIC_SEQ_CST);    \
    } while (0)

/* Clock and reset gates: the spinlock ESP-IDF's periph_ctrl.c, the PHY and every driver take. */
#define LL_PERIPH_ATOMIC() PERIPH_RCC_ATOMIC()

/* The lock of ESP-IDF's rtc_io.c, the DAC, the touch sensor and the sleep code: the RTC pad
 * registers hold fields of other pads and of the hold bits, so a DuneOS read-modify-write of one
 * takes the lock they take. */
extern osal_spinlock_t rtc_spinlock;
#define LL_RTC_ENTER() osal_critical_enter(&rtc_spinlock)
#define LL_RTC_EXIT()  osal_critical_exit(&rtc_spinlock)

#if SOC_RTCIO_PIN_COUNT > 0
/* Which RTC pads are in use is ESP-IDF's table (io_mux.c, its own lock): the pad function and the
 * LP_IO clock of a pad ESP-IDF has not enabled are not touched. */
static inline bool ll_lp_io_in_use(int gpio)
{
    return io_mux_is_lp_io_in_use((gpio_num_t)gpio);
}
#endif

#if SOC_LP_IO_CLOCK_IS_INDEPENDENT
static inline void ll_lp_io_clock(int gpio, bool on)
{
    io_mux_enable_lp_io_clock((gpio_num_t)gpio, on);
}

static inline void ll_lp_io_clock_force_off(int gpio)
{
    io_mux_force_disable_lp_io_clock((gpio_num_t)gpio);
}
#endif

#if SOC_CLK_RC_FAST_SUPPORT_CALIBRATION
#define LL_CLK_PRECISION ESP_CLK_TREE_SRC_FREQ_PRECISION_CACHED
#else
#define LL_CLK_PRECISION ESP_CLK_TREE_SRC_FREQ_PRECISION_APPROX
#endif

static inline uint32_t ll_clk_src_hz(int src, bool exact)
{
    uint32_t hz = 0;
    esp_clk_tree_src_get_freq_hz((soc_module_clk_t)src,
                                 exact ? ESP_CLK_TREE_SRC_FREQ_PRECISION_EXACT : LL_CLK_PRECISION,
                                 &hz);
    return hz;
}

static inline bool ll_clk_src_enable(int src)
{
    return esp_clk_tree_enable_src((soc_module_clk_t)src, true) == ESP_OK;
}

/* The frequency an adjustable source runs at once asked for hz, 0 when it has none. A source another
 * user holds keeps its own. */
static inline uint32_t ll_clk_src_set_hz(int src, uint32_t hz)
{
    uint32_t real = 0;
    (void)esp_clk_tree_src_set_freq_hz((soc_module_clk_t)src, hz, &real);
    return real;
}

/* Give back one reference taken with ll_clk_src_enable. */
static inline void ll_clk_src_disable(int src)
{
    (void)esp_clk_tree_enable_src((soc_module_clk_t)src, false);
}

/* Route a peripheral output signal to a pad through the GPIO matrix, and reserve the pad's
 * output path the way ESP-IDF's drivers do, so a second user is warned about. */
static inline void ll_gpio_route_out(int gpio, uint32_t signal_idx)
{
    if (esp_gpio_reserve(BIT64(gpio)) & BIT64(gpio))
        klog_w("duneos/ll", "GPIO%d was already reserved by another driver", gpio);
    ll_pad_matrix_out(gpio, signal_idx);
}

/* Record a pad an IO MUX function drives, which ll_gpio_route_out does for the matrix. */
static inline void ll_gpio_reserve(int gpio)
{
    if (esp_gpio_reserve(BIT64(gpio)) & BIT64(gpio))
        klog_w("duneos/ll", "GPIO%d was already reserved by another driver", gpio);
}

/* Give a pad's reservation back, for a caller that routes the same pad again. */
static inline void ll_gpio_release(int gpio)
{
    (void)esp_gpio_revoke(BIT64(gpio));
}

#if CONFIG_IDF_TARGET_ESP32S3
#include "esp_private/rtc_clk.h"

/* The USB PHY runs from the PLL: a count ESP-IDF's clock code reads before it switches it off. */
static inline void ll_usb_pll_hold(bool on)
{
    if (on) rtc_clk_bbpll_add_consumer();
    else rtc_clk_bbpll_remove_consumer();
}
#endif

/* An interrupt for a peripheral's source. The flags are ESP-IDF's (ESP_INTR_FLAG_*); a handler that
 * allocates or frees, or code it calls that sits in flash, never takes ESP_INTR_FLAG_IRAM
 * (test_ram02_static_ram.py). */
static inline esp_err_t ll_intr_alloc(int source, int flags, intr_handler_t handler, void *arg,
                                      intr_handle_t *handle)
{
    return esp_intr_alloc(source, flags, handler, arg, handle);
}

static inline esp_err_t ll_intr_free(intr_handle_t handle)
{
    return esp_intr_free(handle);
}

#if CONFIG_IDF_TARGET_ESP32P4
#include "esp_cache.h"

/* Writes back and forgets what the CPU's cache holds of a buffer the CPU will then reach only by its
 * uncached address. The cache's maintenance registers are one set for both cores, behind ESP-IDF's
 * lock, which the display takes as well. */
static inline bool ll_cache_forget(void *p, size_t len)
{
    return esp_cache_msync(p, len, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_INVALIDATE) == ESP_OK;
}
#endif

#if CONFIG_DUNEOS_HAL_ADC
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_private/adc_share_hw_ctrl.h"
#include "esp_private/esp_sleep_internal.h"
#include "esp_private/regi2c_ctrl.h"
#include "esp_private/sar_periph_ctrl.h"

/* On the ESP32 WiFi holds ADC2's lock for as long as it runs. On the ESP32-S3 it never takes it: the
 * hardware arbiter gives ADC2 to the PHY first and flags the sample that lost. ADC1 is free on both. */
static inline bool ll_adc_try_lock(adc_unit_t unit)
{
    return adc_lock_try_acquire(unit) == ESP_OK;
}

static inline void ll_adc_unlock(adc_unit_t unit)
{
    (void)adc_lock_release(unit);
}

/* The SAR power is one count shared with the PHY's power detector. */
static inline void ll_adc_power(bool on)
{
    if (!on) {
        sar_periph_ctrl_adc_oneshot_power_release();
        return;
    }
    sar_periph_ctrl_adc_oneshot_power_acquire();
#if CONFIG_IDF_TARGET_ESP32
    (void)esp_sleep_sub_mode_force_disable(ESP_SLEEP_ANALOG_LOW_POWER_MODE);
#endif
}

static inline void ll_adc_analog_clock(bool on)
{
    if (on) {
        ANALOG_CLOCK_ENABLE();
    } else {
        ANALOG_CLOCK_DISABLE();
    }
}

/* The offset code of a unit and attenuation, from efuse; ESP-IDF's constructor that loads them all is
 * linked only with its one-shot driver. */
static inline void ll_adc_init_code_load(adc_unit_t unit, adc_atten_t atten)
{
#if SOC_ADC_CALIBRATION_V1_SUPPORTED
    adc_calc_hw_calibration_code(unit, atten);
#else
    (void)unit; (void)atten;
#endif
}

#if SOC_ADC_CALIBRATION_V1_SUPPORTED
static inline void ll_adc_init_code_apply(adc_unit_t unit, adc_atten_t atten)
{
    adc_set_hw_calibration_code(unit, atten);
}
#endif

static inline esp_err_t ll_adc_cali_create(adc_unit_t unit, adc_channel_t channel, adc_atten_t atten,
                                           adc_bitwidth_t bits, adc_cali_handle_t *out)
{
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
    const adc_cali_curve_fitting_config_t cfg = {
        .unit_id = unit, .chan = channel, .atten = atten, .bitwidth = bits,
    };
    return adc_cali_create_scheme_curve_fitting(&cfg, out);
#else
    (void)channel;
    const adc_cali_line_fitting_config_t cfg = { .unit_id = unit, .atten = atten, .bitwidth = bits };
    return adc_cali_create_scheme_line_fitting(&cfg, out);
#endif
}

static inline void ll_adc_cali_delete(adc_cali_handle_t cali)
{
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
    (void)adc_cali_delete_scheme_curve_fitting(cali);
#else
    (void)adc_cali_delete_scheme_line_fitting(cali);
#endif
}
#endif
