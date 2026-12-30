/*
 * hal_usb.c — the ESP32-S3's side of the USB connector (hal_usb.h): the two words that survive a
 * reset, the PHY it shares with USB-Serial/JTAG, and the ROM's download mode.
 */
#include "duneos/hal_usb.h"

#include "sdkconfig.h"

#if CONFIG_IDF_TARGET_ESP32S3

#include "duneos/sys_backend.h"
#include "duneos/usb_boot_mode.h"

#include "soc/rtc_cntl_reg.h"
#include "soc/rtc_cntl_struct.h"
#include "soc/soc.h"

_Static_assert(DUNEOS_RTC_FORCE_DOWNLOAD_BOOT == RTC_CNTL_FORCE_DOWNLOAD_BOOT,
               "FORCE_DOWNLOAD_BOOT bit mismatch vs soc/rtc_cntl_reg.h");

/* RTC memory: the free RTC_CNTL_STORE registers belong to the ROM and to deep sleep. */
static DUNEOS_NOINIT uint32_t s_guard;

/* The reset button is a power-on reset for this chip, and so is a power cut: neither says
 * anything about how the run before it went, nor does a wake from deep sleep. */
static bool ended_on_a_fault(void)
{
    switch (esp_reset_reason()) {
    case ESP_RST_SW:          /* a deliberate restart cleared the guard first */
    case ESP_RST_PANIC:
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:
    case ESP_RST_CPU_LOCKUP:
        return true;
    default:
        return false;
    }
}

uint32_t duneos_hal_usb_retained_read(duneos_hal_usb_ret_t word)
{
    if (word == DUNEOS_HAL_USB_RET_MODE) return REG_READ(RTC_CNTL_STORE6_REG);
    return ended_on_a_fault() ? s_guard : 0;
}

void duneos_hal_usb_retained_write(duneos_hal_usb_ret_t word, uint32_t value)
{
    if (word == DUNEOS_HAL_USB_RET_MODE) REG_WRITE(RTC_CNTL_STORE6_REG, value);
    else s_guard = value;
}

/* The selector is in the RTC domain, which a software reset leaves alone. */
void duneos_hal_usb_phy_release(void)
{
    RTCCNTL.usb_conf.sw_hw_usb_phy_sel = 0;
    RTCCNTL.usb_conf.sw_usb_phy_sel = 0;
}

void duneos_hal_usb_core_reset(void)
{
    esp_rom_software_reset_system();
    for (;;) {
    }
}

void duneos_hal_usb_enter_download(void)
{
    duneos_download_perform((volatile uint32_t *)RTC_CNTL_OPTION1_REG, esp_rom_software_reset_system);
    for (;;) {
    }
}

#endif
