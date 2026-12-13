#pragma once

#include <stdbool.h>

/* PWR-01: put the panel to sleep or wake it, under the fb lock so no flush
 * overlaps the command or the 120 ms that follows SLPOUT. Task context only.
 * While asleep FB_FLUSH keeps returning 0 without touching the panel; the wake
 * repaints the whole back-buffer before the backlight is restored to `bl_on`,
 * the last level userspace requested (ignored when going to sleep). */
void drv_fb_st7789_set_sleep(bool sleep, bool bl_on);
