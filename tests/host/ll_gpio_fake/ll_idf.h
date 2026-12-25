#pragma once
#include <stdbool.h>
#include "duneos/osal.h"
#include "esp_err.h"
#include "soc/soc_caps.h"
#include "ll_pad.h"
typedef void (*intr_handler_t)(void *arg);
typedef void *intr_handle_t;
extern osal_spinlock_t rtc_spinlock;
#define LL_RTC_ENTER() osal_critical_enter(&rtc_spinlock)
#define LL_RTC_EXIT()  osal_critical_exit(&rtc_spinlock)
uint64_t esp_gpio_reserve(uint64_t mask);
uint64_t esp_gpio_revoke(uint64_t mask);
uint64_t esp_gpio_is_reserved(uint64_t mask);
bool ll_lp_io_in_use(int gpio);
void ll_lp_io_clock(int gpio, bool on);
void ll_lp_io_clock_force_off(int gpio);
esp_err_t ll_intr_alloc(int source, int flags, intr_handler_t handler, void *arg, intr_handle_t *handle);
esp_err_t ll_intr_free(intr_handle_t handle);
