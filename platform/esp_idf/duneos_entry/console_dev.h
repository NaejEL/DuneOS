#pragma once

#include "sdkconfig.h"

/*
 * Which ports the board's console is, from the `console:` of its board.yaml: a UART, the USB
 * Serial/JTAG port, or none; and whether the text is shown on the USB port as well.
 */
#if CONFIG_ESP_CONSOLE_USB_CDC
#error "console: usb_cdc is the USB port of the ROM, which no board uses; use none, and usb.cdc for a shell"
#endif

#if CONFIG_ESP_CONSOLE_UART_NUM >= 0
#define CONSOLE_ON_UART 1
#else
#define CONSOLE_ON_UART 0
#endif

#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG || CONFIG_ESP_CONSOLE_SECONDARY_USB_SERIAL_JTAG
#define CONSOLE_ON_USJ 1
#else
#define CONSOLE_ON_USJ 0
#endif

/* Where a shell opens that USB port, by whether it is the console or beside it. */
#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
#define CONSOLE_USJ_PATH "/dev/usbserjtag"
#else
#define CONSOLE_USJ_PATH "/dev/secondary"
#endif
