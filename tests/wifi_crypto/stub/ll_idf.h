#pragma once
#include "duneos/osal.h"
void model_rcc_enter(void);
void model_rcc_exit(void);
#define LL_PERIPH_ATOMIC() for (int once_ = (model_rcc_enter(), 1); once_; once_ = 0, model_rcc_exit())
