#pragma once
/*
 * duneos/sys_backend.h — the few calls the kernel makes to the system under it. ESP-IDF has its own version, which
 * comes first in that build's include path (backend/esp_idf), as for osal_backend.h. Elsewhere each function is
 * the platform's (platform/<sdk>/).
 */
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The loader's internal result codes keep ESP-IDF's names and values. */
typedef int esp_err_t;
#define ESP_OK                0
#define ESP_FAIL              (-1)
#define ESP_ERR_NO_MEM        0x101
#define ESP_ERR_INVALID_ARG   0x102
#define ESP_ERR_INVALID_STATE 0x103
#define ESP_ERR_INVALID_SIZE  0x104
#define ESP_ERR_NOT_FOUND     0x105
#define ESP_ERR_NOT_SUPPORTED 0x106
#define ESP_ERR_TIMEOUT       0x107
#define ESP_ERR_NOT_ALLOWED   0x10D

/* The priority of the task that beats for a core's watchdog: just above the apps and their threads, so an app that
 * spins costs the others of its core their share of time and nothing else, and a core where the kernel itself
 * no longer runs is reset. */
#define DUNEOS_SYS_BEAT_PRIORITY 3

/* Memory a reset keeps and a power cycle does not. */
#define DUNEOS_NOINIT __attribute__((section(".noinit")))

void     duneos_sys_restart(void) __attribute__((noreturn));
uint32_t duneos_sys_free_heap(void);
/* This boot follows duneos_sys_restart(). */
bool     duneos_sys_restarted(void);
/* Every character of osal_panic_print() goes to `put` too. */
void     duneos_sys_capture_panic_output(void (*put)(char c));
/* Bytes for whoever watches the board, dropped when nobody does. */
void     duneos_sys_console_write(const char *text, size_t n);
/* One error line of the log, to the same place. */
void     duneos_sys_console_error(const char *tag, const char *line);
