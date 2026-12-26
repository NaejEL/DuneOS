/*
 * MEASURE-01: the 240 MHz trial's dynamic-frequency half. Compiled only into the `--cpu-trial
 * 240dfs` measurement kernel (CONFIG_DUNEOS_DIAG_CPU_DFS): ESP-IDF's power management lets the
 * CPU run at 240 MHz while a task runs and drop to the minimum when every core is idle.
 * project/cpu240-study.md has the procedure and what to read.
 */
#include "esp_pm.h"

#include "duneos/driver_init.h"
#include "duneos/klog.h"

#define TAG "cpu_trial"

static void cpu_trial_register(void)
{
    esp_pm_config_t cfg = {
        .max_freq_mhz = 240,
        .min_freq_mhz = CONFIG_DUNEOS_CPU_TRIAL_MIN_MHZ,
        .light_sleep_enable = false,
    };
    esp_err_t err = esp_pm_configure(&cfg);
    if (err != ESP_OK) {
        klog_e(TAG, "esp_pm_configure(%d..240 MHz) failed: %d", CONFIG_DUNEOS_CPU_TRIAL_MIN_MHZ, (int)err);
        return;
    }
    klog_i(TAG, "dynamic frequency on: %d..240 MHz, no light sleep", CONFIG_DUNEOS_CPU_TRIAL_MIN_MHZ);
}

DUNEOS_DRIVER_REGISTER(9, cpu_trial_register);
