/* boot_guard_s3.c — the record in RTC memory, the reset cause, and the ESP32-S3's download mode. */
#include "boot_guard.h"
#include "fault_record.h"

#include "duneos/klog.h"
#include "rtos_internal.h"
#include "duneos/osal.h"
#include "duneos/vfs.h"

#include "esp_attr.h"
#include "esp_bit_defs.h"
#include "esp_log.h"
#include "esp_private/cache_utils.h"
#include "esp_rom_sys.h"
#include "esp_system.h"
#include "soc/rtc_cntl_reg.h"

static RTC_NOINIT_ATTR boot_guard_record_t s_record;
static osal_static_timer_t s_timer, s_report_timer;

#ifdef DUNEOS_SCHED_TRIAL_FAULT
/* A probe build, never a shipped image: the scheduler is lost some seconds after the start, as DUNEOS_SCHED_TRIAL_FAULT
 * says: 1, a core stops with its interrupts masked; 2, a panic; 3, as 1 while the other core uses the flash. */
static osal_static_timer_t s_fault_timer;

#if DUNEOS_SCHED_TRIAL_FAULT == 3
static void IRAM_ATTR __attribute__((noinline)) flash_alone(void)
{
    spi_flash_disable_interrupts_caches_and_other_cpu();
    spi_flash_enable_interrupts_caches_and_other_cpu();
}

static void flash_reader(void *arg)
{
    (void)arg;
    for (;;) {
        flash_alone();
        osal_delay_ms(5);
    }
}
#endif

static void fault(void *arg)
{
    (void)arg;
#if DUNEOS_SCHED_TRIAL_FAULT == 3
    const osal_task_config_t cfg = { .name = "reader", .func = flash_reader, .stack_size = 4096, .priority = 5,
                                     .core_id = 1 - osal_core_id() };
    osal_task_create(&cfg, NULL);
#endif
    esp_rom_printf("sched: trial fault %d\n", DUNEOS_SCHED_TRIAL_FAULT);
#if DUNEOS_SCHED_TRIAL_FAULT != 2
    __asm__ volatile("rsil a2, 3" : : : "a2");
    for (;;) {
    }
#else
    esp_system_abort("trial fault");
#endif
}
#endif

/* A board with TinyUSB: a PC that has configured the device can always send it to download mode (the 1200-baud touch).
 * Elsewhere the console does not depend on this kernel's tasks. */
extern bool tud_mounted(void) __attribute__((weak));

/* After `usbmode jtag`, or the crash guard, TinyUSB never starts and the PHY stays with USB-Serial/JTAG: a PC reaches the
 * chip there without any code. */
static bool usb_serial_jtag_owns_phy(void)
{
    return (REG_READ(RTC_CNTL_USB_CONF_REG) & (RTC_CNTL_SW_HW_USB_PHY_SEL | RTC_CNTL_SW_USB_PHY_SEL)) == 0u;
}

static void go_to_download(void)
{
    REG_SET_BIT(RTC_CNTL_OPTION1_REG, RTC_CNTL_FORCE_DOWNLOAD_BOOT);
    esp_rom_software_reset_system();
}

/* Attempts that did not come as far as boot_guard_start(). The bootloader's watchdog ends one that hangs. */
#define FIRST_LINES 0xB0070000u
static RTC_NOINIT_ATTR uint32_t s_first_lines;

void boot_guard_first_lines(void)
{
    const uint32_t tried = (s_first_lines & 0xFFFF0000u) == FIRST_LINES ? s_first_lines & 0xFFFFu : 0u;
    s_first_lines = FIRST_LINES | (tried + 1u);
    /* The transceiver goes back to the USB serial/JTAG port, which answers the PC without any code. A warm reset leaves
     * it with the OTG port, where nothing would answer until the kernel's USB driver starts. */
    REG_CLR_BIT(RTC_CNTL_USB_CONF_REG, RTC_CNTL_SW_HW_USB_PHY_SEL | RTC_CNTL_SW_USB_PHY_SEL);
    if (tried >= BOOT_GUARD_MAX) {
        s_first_lines = 0u;
        go_to_download();
    }
}

void boot_guard_start(void)
{
    s_first_lines = 0u;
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
    rtos_report_stacks();
    if (!boot_guard_settle(&s_record, tud_mounted == NULL || tud_mounted() || usb_serial_jtag_owns_phy())) {
        klog_e("sched", "no PC has configured the USB device: this start counts as failed");
        /* The abort runs no shutdown handler, and a card is mounted by now; the wait is bounded and allocates nothing. */
#if DUNEOS_HAS_SD
        duneos_vfs_sd_quiesce();
#endif
        esp_system_abort("unreachable over USB");
    }
}

static void report(void *arg)
{
    (void)arg;
    fault_record_report();
#ifdef DUNEOS_SCHED_TRIAL_REGS
    chip_state_report();
#endif
}

void boot_guard_watch(void)
{
    /* Once the log is up. */
    osal_timer_start(osal_timer_create_static("fault_record", 1000, false, report, &s_report_timer));
#ifdef DUNEOS_SCHED_TRIAL_FAULT
    osal_timer_start(osal_timer_create_static("fault", 3000, false, fault, &s_fault_timer));
#endif
    osal_timer_start(osal_timer_create_static("boot_guard", BOOT_GUARD_STEADY_MS, false, settle, &s_timer));
}
