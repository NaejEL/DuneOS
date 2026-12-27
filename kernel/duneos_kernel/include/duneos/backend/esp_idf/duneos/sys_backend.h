#pragma once
/*
 * duneos/sys_backend.h — the few calls the kernel makes to the system under it, on ESP-IDF. The other
 * platforms' is backend/dsched; the include path picks one, as for osal_backend.h. Names only: the same code.
 */
#include "esp_attr.h"
#include "esp_err.h"
#include <stddef.h>
#include "esp_rom_sys.h"
#include "esp_system.h"

#define DUNEOS_NOINIT RTC_NOINIT_ATTR
#if CONFIG_IDF_TARGET_ESP32P4
#define DUNEOS_NOINIT_LARGE 1    /* 32 KiB of it, 8 KiB on the other chips */
#endif

#define duneos_sys_restart                   esp_restart
#define duneos_sys_free_heap                 esp_get_free_heap_size
#define duneos_sys_restarted()               (esp_reset_reason() == ESP_RST_SW)
#if CONFIG_ESP_CONSOLE_UART
/* platform/esp_idf/log already gives each of these characters to the ring and to the UART: a panic must
 * be readable there. `put` alone would keep it for the next boot's dmesg. */
#define duneos_sys_capture_panic_output(put) ((void)(put))
#else
#define duneos_sys_capture_panic_output(put) esp_rom_install_channel_putc(1, (put))
#endif

/* The board's console, one piece at a time (platform/esp_idf/duneos_entry/console_dev.c). */
void duneos_sys_console_write(const char *text, size_t n);

/* An error of the kernel, already in the dmesg ring, and where every line of ESP-IDF's log goes
 * once a driver takes it from the console (platform/esp_idf/log). */
void duneos_sys_console_error(const char *tag, const char *line);
void duneos_sys_log_sink(void (*console)(const char *text, size_t n));
