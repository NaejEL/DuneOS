#pragma once
#include "hal/gpio_types.h"
#define RTCIO_LL_FUNC_DIGITAL 0
#define RTCIO_LL_OUTPUT_NORMAL 0
void rtcio_ll_function_select(int num, int fn);
void rtcio_ll_output_mode_set(int num, int mode);
void rtcio_ll_output_disable(int num);
void rtcio_ll_input_disable(int num);
void rtcio_ll_pullup_enable(int num);
void rtcio_ll_pullup_disable(int num);
void rtcio_ll_pulldown_enable(int num);
void rtcio_ll_pulldown_disable(int num);
void rtcio_ll_wakeup_enable(int num, gpio_int_type_t t);
void rtcio_ll_wakeup_disable(int num);
void rtcio_ll_force_hold_enable(int num);
void rtcio_ll_force_hold_disable(int num);
