#pragma once

#include "sdkconfig.h"

#include <stdbool.h>

/* SETTINGS-04 (ADR 055). The backlight driver is the single owner of the
 * display's BL line: the panel driver, the screen-idle policy and a userspace
 * /dev/gpiochip0 write all reach the pin through the hooks below. Without the
 * driver every hook is a no-op and the gpiochip keeps the pin. */
#ifdef CONFIG_DUNEOS_DRV_BACKLIGHT

/* The panel asks for light (true) or darkness (false). A userspace write of 1
 * to the BL line lands here too: "on at the current level". */
void backlight_lit(bool on);

/* Screen-idle policy (PWR-01): the line goes dark and the level is kept, then
 * wake restores that level. While off, lit/level changes are only recorded. */
void backlight_screen_off(void);
void backlight_screen_on(void);

/* True when /dev/gpiochip0 must leave this line to the driver. */
bool backlight_owns_pin(int pin);

#else

static inline void backlight_lit(bool on) { (void)on; }
static inline void backlight_screen_off(void) {}
static inline void backlight_screen_on(void) {}
static inline bool backlight_owns_pin(int pin) { (void)pin; return false; }

#endif
