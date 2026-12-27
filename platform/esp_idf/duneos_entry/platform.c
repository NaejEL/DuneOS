/*
 * ESP-IDF's answer to duneos/platform.h (ADR 065), except the console, which is
 * console_dev.c's.
 */

#include "duneos/platform.h"

#include "esp_system.h"
#include "esp_task.h"

#include "duneos/hal_usj.h"
#include "duneos/klog.h"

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

/* The start of a USB Serial/JTAG console: until then its text goes out a character at a time and
 * nothing is read. A UART console is opened by the shell that uses it. */
void duneos_platform_early_console(void)
{
#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
    int rc = duneos_hal_usj_open();
    if (rc != 0) klog_e("duneos", "USB Serial/JTAG console: %d", rc);
#endif
}
