/*
 * tusb_config.h — TinyUSB on the Espressif boards: a full-speed device on the DWC2 controller, on
 * DuneOS's OS layer (tusb_os_custom.h). The RP2350 has its own in platform/pico_sdk/include/.
 */
#pragma once

#include "sdkconfig.h"

#define CFG_TUSB_OS                 OPT_OS_CUSTOM
#define CFG_TUSB_DEBUG              0

#define CFG_TUD_ENABLED             1
#define CFG_TUD_MAX_SPEED           OPT_MODE_FULL_SPEED
#define CFG_TUD_ENDPOINT0_SIZE      64
/* Endpoint and interface numbers in use, not what the controller has (usb_desc.c). */
#define CFG_TUD_ENDPPOINT_MAX       5
#define CFG_TUD_INTERFACE_MAX       4

#define CFG_TUD_DWC2_DMA_ENABLE     1
#if CONFIG_IDF_TARGET_ESP32S3
#define CFG_TUSB_MCU                OPT_MCU_ESP32S3
#elif CONFIG_IDF_TARGET_ESP32P4
#define CFG_TUSB_MCU                OPT_MCU_ESP32P4
/* The driver takes whichever mode this controller reports. */
#define CFG_TUD_DWC2_SLAVE_ENABLE   1
/* The controller writes memory behind the L1 cache: a buffer owns whole lines. */
#define CFG_TUSB_MEM_SECTION        __attribute__((aligned(CONFIG_CACHE_L1_CACHE_LINE_SIZE)))
#else
#error "no USB OTG controller known on this chip"
#endif

#ifdef CONFIG_DUNEOS_DRV_USB_CDC
#define CFG_TUD_CDC                 1
#endif
/* One OUT transfer per packet: with a larger buffer a write of exactly 64 bytes from the PC is a
 * full packet that does not end the transfer, and the line waits for the next keystroke. The
 * receive callback empties this FIFO after every packet, so it holds one. */
#define CFG_TUD_CDC_EP_BUFSIZE      64
#define CFG_TUD_CDC_RX_BUFSIZE      64
#define CFG_TUD_CDC_TX_BUFSIZE      512

#ifdef CONFIG_DUNEOS_DRV_USB_MSC
#define CFG_TUD_MSC                 1
#endif
#if CONFIG_IDF_TARGET_ESP32P4
#define CFG_TUD_MSC_EP_BUFSIZE      8192
#else
#define CFG_TUD_MSC_EP_BUFSIZE      512
#endif
