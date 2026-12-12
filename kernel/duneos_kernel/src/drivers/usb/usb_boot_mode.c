#include "duneos/usb_boot_mode.h"

void duneos_download_perform(volatile uint32_t *option1, void (*reset_hook)(void))
{
    if (option1) *option1 |= DUNEOS_RTC_FORCE_DOWNLOAD_BOOT;
    if (reset_hook) reset_hook();
}
