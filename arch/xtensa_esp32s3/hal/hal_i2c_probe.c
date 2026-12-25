/*
 * Comparison probe of HAL-LL-01 stage LL-5 (chosen at configure time by DUNEOS_HAL_I2C_PROBE=1,
 * arch.cmake): never in a shipped image. Both backends, hal_i2c.c and hal_i2c_idf.c, call
 * duneos_hal_i2c_probe_note() after each transfer; at the second one since the bus was opened this
 * file reads the controller's timing, filter and SCL timeout registers back with the LL getters and
 * the two pads' routing, and logs them. The first transfer is skipped because ESP-IDF's driver
 * programs the bus timing when a device's first transfer starts, not when the bus is created.
 * The same file measures either backend, so the two transcripts differ only in the first field.
 */
#include "sdkconfig.h"
#include "board_config.h"

#if defined(CONFIG_DUNEOS_DRV_I2C) && defined(DUNEOS_HAL_I2C_PROBE)

#include "duneos/klog.h"

#include "ll_idf.h"

#include "hal/gpio_ll.h"
#include "hal/i2c_ll.h"
#include "hal/i2c_periph.h"

#include <stdint.h>

static const char *TAG = "duneos/i2c_probe";

extern const char duneos_hal_i2c_idf_marker __attribute__((weak));

static int s_transfers;

static void pad_line(const char *name, int gpio, uint32_t expect_sig)
{
    gpio_io_config_t io;
    gpio_ll_get_io_config(GPIO_LL_GET_HW(0), gpio, &io);
    klog_i(TAG, "%s pad %d: sig_out=%u expect_sig=%u pu=%u od=%u ie=%u level=%d", name, gpio,
           (unsigned)io.sig_out, (unsigned)expect_sig, (unsigned)io.pu, (unsigned)io.od,
           (unsigned)io.ie, gpio_ll_get_level(GPIO_LL_GET_HW(0), gpio));
}

void duneos_hal_i2c_probe_note(int port)
{
    if (port < 0) {
        s_transfers = 0;
        return;
    }
    if (++s_transfers != 2)
        return;

    i2c_dev_t *hw = I2C_LL_GET_HW(port);
    int high, low, wait_high, setup_s, hold_s, setup_p, hold_p, sample, hold, tout;
    uint8_t filter;

    i2c_ll_get_scl_clk_timing(hw, &high, &low, &wait_high);
    i2c_ll_get_start_timing(hw, &setup_s, &hold_s);
    i2c_ll_get_stop_timing(hw, &setup_p, &hold_p);
    i2c_ll_get_sda_timing(hw, &sample, &hold);
    i2c_ll_get_tout(hw, &tout);
    i2c_ll_master_get_filter(hw, &filter);

    klog_i(TAG, "backend=%s, esp-idf 6.1.1, port %d, %u Hz", &duneos_hal_i2c_idf_marker ? "idf" : "ll",
           port, (unsigned)DUNEOS_I2C0_FREQ_HZ);
    klog_i(TAG, "scl: high=%d low=%d wait_high=%d filter=%u tout=%d", high, low, wait_high,
           (unsigned)filter, tout);
    klog_i(TAG, "start: setup=%d hold=%d stop: setup=%d hold=%d sda: sample=%d hold=%d", setup_s, hold_s,
           setup_p, hold_p, sample, hold);
    pad_line("sda", DUNEOS_I2C0_SDA_PIN, i2c_periph_signal[port].sda_out_sig);
    pad_line("scl", DUNEOS_I2C0_SCL_PIN, i2c_periph_signal[port].scl_out_sig);
}

#endif
