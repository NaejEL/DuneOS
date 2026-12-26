/*
 * ESP-IDF's answer to duneos/platform.h (ADR 065), except the console passthrough,
 * which is vfs_esp.c's.
 */

#include "duneos/platform.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>

#include "esp_err.h"
#include "esp_system.h"
#include "esp_task.h"
#ifdef CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#endif

#include "esp_log.h"
#include "duneos/hal_uart.h"
#include "duneos/klog.h"
#include "console_log.h"
#include "vfs_esp.h"

static int log_open(const char *path, int flags)
{
    int h = __real__open_r(__getreent(), path, flags, 0);
    return h < 0 ? -EIO : h;
}

/* A UART console takes the log through the port's own writer once it is open, so that a line is
 * never cut by a shell write; before that, and on every other console, through the console file. */
static ssize_t log_write(int handle, const void *buf, size_t n)
{
    int rc = duneos_hal_uart_console_write(buf, n);
    if (rc >= 0) return rc;
    return __real__write_r(__getreent(), handle, buf, n);
}

/* ESP-IDF 6.1 opens stdin, stdout and stderr as fds 0, 1 and 2 of the native table, and a
 * captured run replaces fd 1 with /dev/shellpipe: the log must not go through them. */
static void console_log_install(void)
{
    static const console_log_ops_t ops = { .open = log_open, .write = log_write };
    if (console_log_open(&ops) == 0) esp_log_set_vprintf(console_log_vprintf);
}

duneos_reset_cause_t duneos_platform_reset_cause(void)
{
    switch (esp_reset_reason()) {
    case ESP_RST_TASK_WDT: return DUNEOS_RESET_TASK_WDT;
    case ESP_RST_INT_WDT:  return DUNEOS_RESET_INT_WDT;
    case ESP_RST_PANIC:    return DUNEOS_RESET_PANIC;
    case ESP_RST_DEEPSLEEP: return DUNEOS_RESET_DEEP_SLEEP;
    default:               return DUNEOS_RESET_OTHER;
    }
}

/* ESP_TASK_MAIN_STACK, NOT CONFIG_ESP_MAIN_TASK_STACK_SIZE: ESP-IDF creates main_task
 * with the Kconfig value plus TASK_EXTRA_STACK_SIZE (esp_task.h:57, app_startup.c:81),
 * which is 512 B unless CONFIG_LIBC_NEWLIB_NANO_FORMAT is set — this is a picolibc
 * build and never sets it. */
uint32_t duneos_platform_boot_stack_bytes(void)
{
    return (uint32_t)ESP_TASK_MAIN_STACK;
}

/* Wires stdin/stdout through the USB Serial/JTAG hardware peripheral. Only compiled
 * when CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y — the SoC has the peripheral and it is the
 * selected console. Plain ESP32 has no USB hardware; TinyUSB CDC boards use a
 * different path. */
#ifdef CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
static const char *TAG = "duneos";

void duneos_platform_early_console(void)
{
    usb_serial_jtag_driver_config_t cfg = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    esp_err_t err = usb_serial_jtag_driver_install(&cfg);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        klog_e(TAG, "usb_serial_jtag_driver_install: %s", esp_err_to_name(err));
        return;
    }
    usb_serial_jtag_vfs_use_driver();
    usb_serial_jtag_vfs_set_rx_line_endings(ESP_LINE_ENDINGS_CR);
    usb_serial_jtag_vfs_set_tx_line_endings(ESP_LINE_ENDINGS_CRLF);
    fcntl(fileno(stdin),  F_SETFL, 0);
    fcntl(fileno(stdout), F_SETFL, 0);
    console_log_install();
}
#else
void duneos_platform_early_console(void) { console_log_install(); }
#endif
