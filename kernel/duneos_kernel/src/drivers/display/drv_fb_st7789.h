#pragma once

#include <stdbool.h>
#include <stddef.h>

/* PWR-01: put the panel to sleep or wake it, under the fb lock so no flush
 * overlaps the command or the 120 ms that follows SLPOUT. Task context only.
 * While asleep FB_FLUSH keeps returning 0 without touching the panel; the wake
 * repaints the whole back-buffer before the backlight driver restores its
 * current level (ADR 056). */
void drv_fb_st7789_set_sleep(bool sleep);

/* SHOTS-01: true once the back-buffer exists. */
bool drv_fb_st7789_present(void);

/* SHOTS-01: copy the whole back-buffer (`len` must be the frame size) into `dst`
 * as it stands at the end of the next FB_FLUSH/FB_FLUSH_RECT, under the fb lock,
 * so the copy is a frame the app finished and not one it is drawing. When no
 * flush arrives within SHOT_FLUSH_WAIT_MS the buffer is copied as it is. Waits
 * at most that long; task context only. Returns 0 or -errno. */
int drv_fb_st7789_capture(void *dst, size_t len);
