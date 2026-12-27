#pragma once
/* What bspgen's `console:` makes of ESP-IDF's options. */
#if TEST_CONSOLE == 1      /* uart */
#define CONFIG_ESP_CONSOLE_UART_NUM 0
#else
#define CONFIG_ESP_CONSOLE_UART_NUM (-1)
#endif
#if TEST_CONSOLE == 2      /* usb_jtag */
#define CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG 1
#endif
#if TEST_CONSOLE == 3      /* none, on a chip that has the port */
#define CONFIG_ESP_CONSOLE_SECONDARY_USB_SERIAL_JTAG 1
#endif
