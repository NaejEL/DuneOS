/*
 * hal_usb_dwc2.c — TinyUSB's DWC2 device driver, compiled from the unpatched submodule with
 * DuneOS's port layer in place of dwc2_esp32.h, which names FreeRTOS and ESP-IDF's interrupt
 * allocator and has no option for another: its include guard is defined here, so that
 * dwc2_common.h finds the symbols it lists already there. Read dwc2_esp32.h again when the
 * submodule moves.
 *
 * This file cannot include duneos/osal.h: TinyUSB's OS layer has names of its own for the same.
 */
#include "tusb_option.h"

#if CFG_TUD_ENABLED

#include "common/tusb_common.h"
#include "osal/osal.h"
#include "portable/synopsys/dwc2/dwc2_type.h"
#include "soc/usb_wrap_struct.h"

#include "duneos/hal_usb.h"
#include "usb_out_start.h"

#define TUSB_DWC2_ESP32_H_

/* The full-speed controller only, port 0 on both chips: 7 endpoints, 5 of them IN at a time. */
#define DWC2_EP_MAX 7
#if TU_CHECK_MCU(OPT_MCU_ESP32P4)
#define OTG_FS_BASE 0x50040000UL
#else
#define OTG_FS_BASE 0x60080000UL
#endif

static const dwc2_controller_t _dwc2_controller[] = {
    { .reg_base = OTG_FS_BASE, .ep_count = DWC2_EP_MAX, .ep_in_count = 5, .ep_fifo_size = 1024 },
};

void dcd_int_handler(uint8_t rhport);

static void otg_isr(void)
{
    dcd_int_handler(0);
}

/* A refused interrupt is seen by the caller of the start (duneos_hal_usb_otg_intr_on). */
#define dwc2_dcd_int_enable(_rhport)   ((void)duneos_hal_usb_otg_intr(otg_isr))
#define dwc2_dcd_int_disable(_rhport)  ((void)duneos_hal_usb_otg_intr(NULL))
#define dwc2_remote_wakeup_delay()     osal_task_delay(1)
#define dwc2_phy_init(_dwc2, _type)    ((void)(_dwc2))
#define dwc2_phy_update(_dwc2, _type)  ((void)(_dwc2))

#if CFG_TUD_MEM_DCACHE_ENABLE
#define dwc2_dcache_clean(_buf, _n)       duneos_hal_usb_cache_sync((_buf), (_n), true)
#define dwc2_dcache_invalidate(_buf, _n) \
    duneos_hal_usb_cache_sync(usb_out_start((_buf), XFER_CTL_BASE(0, TUSB_DIR_OUT)->buffer, \
                                            CONFIG_CACHE_L1_CACHE_LINE_SIZE), (_n), false)
#define dwc2_dcache_clean_invalidate(_buf, _n) \
    (duneos_hal_usb_cache_sync((_buf), (_n), true) && duneos_hal_usb_cache_sync((_buf), (_n), false))
#endif

#include "portable/synopsys/dwc2/dwc2_common.c"
#include "portable/synopsys/dwc2/dcd_dwc2.c"

/* Built with DMA alone, the driver does nothing on a core without it. */
bool duneos_hal_usb_dwc2_usable(void)
{
    return CFG_TUD_DWC2_SLAVE_ENABLE || dma_device_enabled(DWC2_REG(0));
}

#endif
