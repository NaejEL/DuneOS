#pragma once
/* The real ll_idf.h needs ESP-IDF's clock code; the engines need only its lock. */
#include "duneos/osal.h"
extern osal_spinlock_t rcc_lock;
#define LL_PERIPH_ATOMIC() \
    for (int __DECLARE_RCC_ATOMIC_ENV = (osal_critical_enter(&rcc_lock), 1); __DECLARE_RCC_ATOMIC_ENV; \
         __DECLARE_RCC_ATOMIC_ENV = 0, osal_critical_exit(&rcc_lock))
