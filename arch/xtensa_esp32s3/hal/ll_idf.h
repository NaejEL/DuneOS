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

static inline void ll_clk_src_disable(int src)
{
    (void)esp_clk_tree_enable_src((soc_module_clk_t)src, false);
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
    gpio_matrix_output((gpio_num_t)gpio, signal_idx, false, false);
}

/* Give a pad's reservation back, for a caller that routes the same pad again. */
static inline void ll_gpio_release(int gpio)
{
    (void)esp_gpio_revoke(BIT64(gpio));
}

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
