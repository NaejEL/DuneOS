/* boot_guard_s3.c — the record in RTC memory, the reset cause, and the ESP32-S3's download mode. */
#include "boot_guard.h"

#include "duneos/klog.h"
#include "duneos/osal.h"

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_system.h"
#include "soc/rtc_cntl_reg.h"

static RTC_NOINIT_ATTR boot_guard_record_t s_record;
static osal_static_timer_t s_timer;

/* A board with TinyUSB: a PC that has configured the device can always send it to download mode (the 1200-baud touch).
 * Elsewhere the console does not depend on this kernel's tasks. */
extern bool tud_mounted(void) __attribute__((weak));

static void go_to_download(void)
{
    REG_SET_BIT(RTC_CNTL_OPTION1_REG, RTC_CNTL_FORCE_DOWNLOAD_BOOT);
    esp_rom_software_reset_system();
}

void boot_guard_start(void)
{
    const esp_reset_reason_t why = esp_reset_reason();
    const bool fault = why == ESP_RST_PANIC || why == ESP_RST_INT_WDT || why == ESP_RST_TASK_WDT || why == ESP_RST_WDT;
    if (boot_guard_begin(&s_record, fault)) {
        ESP_EARLY_LOGE("sched", "%u starts failed in a row: to the ROM's download mode", BOOT_GUARD_MAX);
        go_to_download();
    }
    if (s_record.failures != 0u) {
        ESP_EARLY_LOGW("sched", "the last %u start(s) failed, reset cause %d", (unsigned)s_record.failures, (int)why);
    }
}

static void settle(void *arg)
{
    (void)arg;
    if (!boot_guard_settle(&s_record, tud_mounted == NULL || tud_mounted())) {
        klog_e("sched", "no PC has configured the USB device: this start counts as failed");
        esp_system_abort("unreachable over USB");
    }
}

void boot_guard_watch(void)
{
    osal_timer_start(osal_timer_create_static("boot_guard", BOOT_GUARD_STEADY_MS, false, settle, &s_timer));
}
