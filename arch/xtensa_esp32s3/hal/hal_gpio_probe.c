/*
 * Comparison probe of HAL-LL-01 stage LL-7 (chosen at configure time by the environment,
 * arch.cmake): never in a shipped image. It only reads: after boot it prints the pad configuration
 * and level of every valid GPIO with the LL getter, in either backend, so the two transcripts can
 * be diffed. It drives no pad: a board file marks no pad free, and two pads must not move.
 */
#include "sdkconfig.h"

#include "duneos/driver_init.h"
#include "duneos/hal_gpio.h"
#include "duneos/klog.h"

#include "ll_idf.h"

#include "hal/gpio_ll.h"
#include "hal/gpio_types.h"
#include "soc/gpio_struct.h"
#if defined(CONFIG_IDF_TARGET_ESP32)
#include "hal/rtc_io_ll.h"
#include "hal/rtc_io_periph.h"
#endif

#include <stdint.h>

static const char *TAG = "duneos/gpio_probe";

extern const char duneos_hal_gpio_idf_marker __attribute__((weak));

static void probe_run(void)
{
    klog_i(TAG, "backend=%s, esp-idf 6.1.1, %d pads", &duneos_hal_gpio_idf_marker ? "idf" : "ll",
           duneos_hal_gpio_count());
    for (int g = 0; g < GPIO_PIN_COUNT; g++) {
        if (!GPIO_IS_VALID_GPIO(g))
            continue;
        gpio_io_config_t io = { 0 };
        gpio_ll_get_io_config(GPIO_LL_GET_HW(0), (uint32_t)g, &io);
#if defined(CONFIG_IDF_TARGET_ESP32)
        /* The pulls of an RTC pad are RTC registers; the IO_MUX bits read here are not them. */
        if (rtc_io_num_map[g] >= 0) {
            io.pu = rtcio_ll_is_pullup_enabled(rtc_io_num_map[g]);
            io.pd = rtcio_ll_is_pulldown_enabled(rtc_io_num_map[g]);
        }
#endif
        klog_i(TAG, "gpio%d fun=%u sig=%u pu=%u pd=%u ie=%u oe=%u oectl=%u od=%u slp=%u itype=%u lvl=%d", g,
               (unsigned)io.fun_sel, (unsigned)io.sig_out, (unsigned)io.pu, (unsigned)io.pd,
               (unsigned)io.ie, (unsigned)io.oe, (unsigned)io.oe_ctrl_by_periph, (unsigned)io.od,
               (unsigned)io.slp_sel, (unsigned)GPIO_LL_GET_HW(0)->pin[g].int_type,
               duneos_hal_gpio_get_level(g));
    }
}

DUNEOS_DRIVER_REGISTER(9, probe_run);
