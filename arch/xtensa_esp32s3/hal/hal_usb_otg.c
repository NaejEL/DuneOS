/*
 * hal_usb_otg.c — the full-speed OTG controller in device mode: clock, reset, internal PHY, OTG
 * signals and interrupt (duneos/hal_usb.h), on hal/usb_wrap_ll.h. It serves the ESP32-S3 and,
 * through arch/riscv32, the ESP32-P4 (port 0, the full-speed one). What ESP-IDF's usb_phy.c does
 * for these two cases, and nothing else of it.
 */
#include "duneos/hal_usb.h"

#include "sdkconfig.h"
#include "soc/soc_caps.h"

#if CONFIG_IDF_TARGET_ESP32S3 || CONFIG_IDF_TARGET_ESP32P4

#include "ll_idf.h"

#include <errno.h>

#include "esp_mac.h"
#include "hal/gpio_ll.h"
#include "hal/usb_wrap_ll.h"
#include "soc/gpio_pins.h"
#include "soc/gpio_sig_map.h"
#include "soc/interrupts.h"

#if CONFIG_IDF_TARGET_ESP32P4
#include "esp_cache.h"

#define OTG_INTR_SOURCE  ETS_USB_OTG11_CH0_INTR_SOURCE
#define SIG_IDDIG        USB_OTG11_IDDIG_PAD_IN_IDX
#define SIG_BVALID       USB_SRP_BVALID_PAD_IN_IDX
#define SIG_VBUSVALID    USB_OTG11_VBUSVALID_PAD_IN_IDX
#define SIG_AVALID       USB_OTG11_AVALID_PAD_IN_IDX
#else
#define OTG_INTR_SOURCE  ETS_USB_INTR_SOURCE
#define SIG_IDDIG        USB_OTG_IDDIG_IN_IDX
#define SIG_BVALID       USB_SRP_BVALID_IN_IDX
#define SIG_VBUSVALID    USB_OTG_VBUSVALID_IN_IDX
#define SIG_AVALID       USB_OTG_AVALID_IN_IDX

#define PHY_DM_GPIO      19
#define PHY_DP_GPIO      20
#endif

static intr_handle_t s_intr;

static void otg_signal(uint32_t signal, bool high)
{
    gpio_ll_set_input_signal_matrix_source(GPIO_LL_GET_HW(0), signal,
                                           high ? GPIO_MATRIX_CONST_ONE_INPUT : GPIO_MATRIX_CONST_ZERO_INPUT,
                                           false);
}

void duneos_hal_usb_otg_start(void)
{
    LL_PERIPH_ATOMIC() {
        usb_wrap_ll_enable_bus_clock(true);
        usb_wrap_ll_reset_register();
    }
    usb_wrap_ll_enable_automatic_phy_control(&USB_WRAP);
#if CONFIG_IDF_TARGET_ESP32P4
    /* Which of the two PHYs is hal_usb.c's choice, made before. */
    usb_wrap_ll_phy_set_defaults(&USB_WRAP);
#else
    usb_wrap_ll_phy_enable_external(&USB_WRAP, false);
    usb_wrap_ll_phy_enable_pad(&USB_WRAP, true);
#endif
    /* No VBUS or ID pin is wired: a constant B session, which makes the controller a device. */
    otg_signal(SIG_IDDIG, true);
    otg_signal(SIG_BVALID, true);
    otg_signal(SIG_VBUSVALID, true);
    otg_signal(SIG_AVALID, false);
#if CONFIG_IDF_TARGET_ESP32S3
    ll_usb_pll_hold(true);
    gpio_ll_set_drive_capability(GPIO_LL_GET_HW(0), PHY_DM_GPIO, GPIO_DRIVE_CAP_3);
    gpio_ll_set_drive_capability(GPIO_LL_GET_HW(0), PHY_DP_GPIO, GPIO_DRIVE_CAP_3);
#endif
}

void duneos_hal_usb_otg_stop(void)
{
    (void)duneos_hal_usb_otg_intr(NULL);
    usb_wrap_ll_phy_disable_pull_override(&USB_WRAP);
#if CONFIG_IDF_TARGET_ESP32S3
    ll_usb_pll_hold(false);
#endif
    LL_PERIPH_ATOMIC() {
        usb_wrap_ll_enable_bus_clock(false);
    }
}

static void on_intr(void *arg)
{
    ((void (*)(void))arg)();
}

int duneos_hal_usb_otg_intr(void (*handler)(void))
{
    if (s_intr) {
        (void)ll_intr_free(s_intr);
        s_intr = NULL;
    }
    if (!handler) return 0;
    return ll_intr_alloc(OTG_INTR_SOURCE, ESP_INTR_FLAG_LOWMED, on_intr, (void *)handler, &s_intr) == ESP_OK
               ? 0 : -ENOSPC;
}

bool duneos_hal_usb_otg_intr_on(void)
{
    return s_intr != NULL;
}

bool duneos_hal_usb_chip_mac(uint8_t mac[6])
{
    return esp_efuse_mac_get_default(mac) == ESP_OK;
}

#if CONFIG_IDF_TARGET_ESP32P4
bool duneos_hal_usb_cache_sync(const void *buf, size_t n, bool to_memory)
{
    const size_t line = CONFIG_CACHE_L1_CACHE_LINE_SIZE;
    return esp_cache_msync((void *)buf, (n + line - 1u) & ~(line - 1u),
                           ESP_CACHE_MSYNC_FLAG_TYPE_DATA |
                           (to_memory ? ESP_CACHE_MSYNC_FLAG_DIR_C2M : ESP_CACHE_MSYNC_FLAG_DIR_M2C)) == ESP_OK;
}
#endif

#endif /* ESP32-S3 or ESP32-P4 */
