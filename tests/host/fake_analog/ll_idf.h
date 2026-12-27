#pragma once
#include "duneos/osal.h"
extern osal_spinlock_t rtc_spinlock;
extern int g_gates;
#define LL_PERIPH_ATOMIC() for (int once = 1, __DECLARE_RCC_ATOMIC_ENV __attribute__((unused)); once ? (g_gates++, 1) : 0; g_gates--, once = 0)
