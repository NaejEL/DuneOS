/*
 * hal_usb.c — the ESP32-P4's side of the shared USB connector (hal_usb.h).
 *
 * The connector in use is on PHY 0. By default USB-Serial-JTAG owns PHY 0 and the
 * full-speed OTG controller PHY 1; LP_SYS.usb_ctrl swaps them. That selector lives in the
 * low-power domain, so neither esp_restart() nor a core reset gives it back: the driver
 * calls duneos_hal_usb_phy_release() before every restart it asks for, and from an
 * esp_restart() shutdown handler for the callers that do not know about it.
 */

#include "board_config.h"

#ifdef DUNEOS_USB_OTG_PHY

#include "duneos/hal_usb.h"
#include "duneos/usb_boot_mode.h"

#include <string.h>

#include "duneos/osal.h"
#include "esp_rom_sys.h"
#include "hal/gpio_ll.h"
#include "ll_idf.h"
#include "soc/efuse_struct.h"
#include "soc/lp_system_reg.h"
#include "soc/lp_system_struct.h"
#include "soc/lp_wdt_reg.h"
#include "soc/rtc.h"
#include "soc/soc.h"
#include "soc/usb_serial_jtag_struct.h"

#define USB_PHY0_DM_GPIO   24
#define USB_PHY0_DP_GPIO   25

#define LPWDT_WKEY         0x50D83AA1u
#define LPWDT_STG_RESET_RTC 4u

static volatile uint32_t *retained_reg(duneos_hal_usb_ret_t word)
{
    return (volatile uint32_t *)(word == DUNEOS_HAL_USB_RET_MODE ? LP_SYSTEM_REG_LP_STORE11_REG
                                                                : LP_SYSTEM_REG_LP_STORE12_REG);
}

uint32_t duneos_hal_usb_retained_read(duneos_hal_usb_ret_t word)
{
    return *retained_reg(word);
}

void duneos_hal_usb_retained_write(duneos_hal_usb_ret_t word, uint32_t value)
{
    *retained_reg(word) = value;
}

void duneos_hal_usb_phy_take(void)
{
    LP_SYS.usb_ctrl.sw_hw_usb_phy_sel = 1;
    LP_SYS.usb_ctrl.sw_usb_phy_sel = 1;

    /* USB-Serial-JTAG now sits on PHY 1 = GPIO26/27, which this board wires to /dev/uart1
     * and the RS-485 driver: its pad must not drive them. */
    USB_SERIAL_JTAG.conf0.usb_pad_enable = 0;

    /* esp_hw_support's usb_phy.c raises the drive strength of GPIO26/27 only. */
    gpio_ll_set_drive_capability(GPIO_LL_GET_HW(0), USB_PHY0_DM_GPIO, GPIO_DRIVE_CAP_3);
    gpio_ll_set_drive_capability(GPIO_LL_GET_HW(0), USB_PHY0_DP_GPIO, GPIO_DRIVE_CAP_3);
}

void duneos_hal_usb_phy_release(void)
{
    LP_SYS.usb_ctrl.sw_usb_phy_sel = 0;
    LP_SYS.usb_ctrl.sw_hw_usb_phy_sel = 0;
    USB_SERIAL_JTAG.conf0.usb_pad_enable = 1;
}

static bool phys_swapped(void)
{
    return LP_SYS.usb_ctrl.sw_hw_usb_phy_sel && LP_SYS.usb_ctrl.sw_usb_phy_sel;
}

bool duneos_hal_usb_pin_shared(int gpio)
{
    return duneos_usb_pin_needs_raw(phys_swapped(), gpio);
}

bool duneos_hal_usb_efuse_phy_sel(void)
{
    return EFUSE.rd_repeat_data0.usb_phy_sel != 0;
}

bool duneos_hal_usb_jtag_pad_enabled(void)
{
    return USB_SERIAL_JTAG.conf0.usb_pad_enable != 0;
}

void duneos_hal_usb_core_reset(void)
{
    esp_rom_software_reset_system();
    for (;;) {
    }
}

/* kernel/duneos_kernel/src/liveness_guard.c reboots a stuck kernel path from this task. */
#define LIVENESS_TASK_NAME "duneos_live"

bool duneos_hal_usb_restart_is_fault(void)
{
    const char *name = osal_task_name(NULL);
    return name != NULL && strcmp(name, LIVENESS_TASK_NAME) == 0;
}

void duneos_hal_usb_lpwdt_arm(uint32_t timeout_ms)
{
    uint64_t ticks = (uint64_t)rtc_clk_slow_freq_get_hz() * timeout_ms / 1000u;
    if (ticks > 0xFFFFFFFFu) ticks = 0xFFFFFFFFu;

    REG_WRITE(LP_WDT_WPROTECT_REG, LPWDT_WKEY);
    REG_WRITE(LP_WDT_CONFIG1_REG, (uint32_t)ticks);
    REG_WRITE(LP_WDT_CONFIG0_REG,
              LP_WDT_WDT_EN | (LPWDT_STG_RESET_RTC << LP_WDT_WDT_STG0_S) |
              (7u << LP_WDT_WDT_SYS_RESET_LENGTH_S) | (7u << LP_WDT_WDT_CPU_RESET_LENGTH_S));
    REG_WRITE(LP_WDT_FEED_REG, BIT(31));
    REG_WRITE(LP_WDT_WPROTECT_REG, 0);
}

void duneos_hal_usb_lpwdt_disarm(void)
{
    REG_WRITE(LP_WDT_WPROTECT_REG, LPWDT_WKEY);
    REG_WRITE(LP_WDT_CONFIG0_REG, 0);
    REG_WRITE(LP_WDT_WPROTECT_REG, 0);
}

#endif /* DUNEOS_USB_OTG_PHY */
