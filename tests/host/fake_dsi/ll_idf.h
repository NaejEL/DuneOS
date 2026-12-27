#pragma once
/* The thin layer and the interrupt lines, for test_hal_ll_dsi.c: every thing taken is counted. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "duneos/osal.h"
typedef int esp_err_t;
#define ESP_OK 0
#define BIT(n) (1u << (n))
typedef struct intr_handle_data_t *intr_handle_t;
typedef void (*intr_handler_t)(void *arg);
#define ESP_INTR_FLAG_LOWMED 0xE
#define ESP_INTR_FLAG_IRAM   (1 << 10)
esp_err_t ll_intr_alloc(int source, int flags, intr_handler_t fn, void *arg, intr_handle_t *h);
esp_err_t ll_intr_free(intr_handle_t h);
uint32_t  ll_clk_src_hz(int src, bool exact);
bool      ll_clk_src_enable(int src);
void      ll_clk_src_disable(int src);
bool      ll_cache_forget(void *p, size_t len);
bool      ll_cache_drop(void *p, size_t len);
void      ll_cache_write_back(const void *p, size_t len);
extern int g_gates;
#define LL_PERIPH_ATOMIC() for (int once = 1; once ? (g_gates++, 1) : 0; g_gates--, once = 0)
void fake_gate(const char *what, bool on);
