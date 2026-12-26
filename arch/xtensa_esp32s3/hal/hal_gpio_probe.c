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
#include <stdio.h>

static const char *TAG = "duneos/gpio_probe";

extern const char duneos_hal_gpio_idf_marker __attribute__((weak));

/* Pads per klog line: the ring holds 7680 B, a line costs about 30 B of prefix, so 45 pads one per line
 * lose the first ones (and the backend line) before klog is read. */
#define PADS_PER_LINE 6

static void probe_run(void)
{
    klog_i(TAG, "backend=%s, esp-idf 6.1.1, %d pads", &duneos_hal_gpio_idf_marker ? "idf" : "ll",
           duneos_hal_gpio_count());
    klog_i(TAG, "pad:fun,sig(3),flags(2: pu pd ie oe ec od sl, bit 0 first),intr type,level; all hex");
    char line[PADS_PER_LINE * 14 + 2];
    int len = 0;
    int n = 0;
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
        unsigned flags = (unsigned)io.pu | (unsigned)io.pd << 1 | (unsigned)io.ie << 2 |
                         (unsigned)io.oe << 3 | (unsigned)io.oe_ctrl_by_periph << 4 |
                         (unsigned)io.od << 5 | (unsigned)io.slp_sel << 6;
        len += snprintf(line + len, sizeof line - (size_t)len, "%x:%x%03x%02x%x%x ", g,
                        (unsigned)io.fun_sel, (unsigned)io.sig_out & 0xfffu, flags,
                        (unsigned)GPIO_LL_GET_HW(0)->pin[g].int_type & 0xfu,
                        duneos_hal_gpio_get_level(g) & 1);
        if (++n % PADS_PER_LINE == 0) {
            klog_i(TAG, "%s", line);
            len = 0;
        }
    }
    if (len > 0)
        klog_i(TAG, "%s", line);
}

DUNEOS_DRIVER_REGISTER(9, probe_run);
