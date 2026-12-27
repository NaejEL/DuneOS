#pragma once
#include <stdbool.h>
extern int g_lp_clock, g_lp_unlocked, g_locked_rtc;
static inline void rtcio_ll_enable_io_clock(bool on) { g_lp_clock = on; g_lp_unlocked += !g_locked_rtc; }
