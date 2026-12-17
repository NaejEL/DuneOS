#pragma once

#include <stdbool.h>
#include <stddef.h>

/* PWR-01: put the panel to sleep or wake it, under the fb lock so no flush
 * overlaps the command or the 120 ms that follows SLPOUT. Task context only.
 * While asleep FB_FLUSH keeps returning 0 without touching the panel; the wake
 * repaints the whole back-buffer before the backlight driver restores its
 * current level (ADR 056). */
void drv_fb_st7789_set_sleep(bool sleep);

/* SHOTS-01: copy `len` bytes of the back-buffer from byte offset `off` (clipped
 * to the buffer) under the fb lock. Returns the bytes copied. */
size_t drv_fb_st7789_snapshot(size_t off, void *dst, size_t len);
