#pragma once

#include "sdkconfig.h"
#include "board_config.h"
#include "duneos/input_ioctl.h"

#include <stdbool.h>
#include <stdint.h>

/* PWR-01 (ADR 051). Compiled in only on a board that declares a display,
 * `power.screen_off_s` and an input source (screen_power.c lives in drv_input's
 * translation set); elsewhere every hook below is a no-op. */
#if defined(DUNEOS_HAVE_DISPLAY) && defined(DUNEOS_POWER_SCREEN_OFF_S) && defined(CONFIG_DUNEOS_DRV_INPUT)
#define DUNEOS_SCREEN_POWER 1
#else
#define DUNEOS_SCREEN_POWER 0
#endif

#if DUNEOS_SCREEN_POWER

void screen_power_init(void);

/* Called by drv_input with its ring lock held, from task or ISR context. Sets
 * *wake when the screen must be lit; the caller then calls screen_power_kick()
 * once the lock is released. kick returns true when an ISR must yield. */
bool screen_power_decide(const input_event_t *ev, bool *wake);
bool screen_power_kick(bool from_isr);

int  screen_power_get_timeout(uint32_t *seconds);
int  screen_power_set_timeout(uint32_t seconds);

/* Gate for a userspace write to the backlight line: false while the screen is
 * off, the level is remembered and applied on wake. */
bool screen_power_bl_write_allowed(int pin, int level);

#else

static inline void screen_power_init(void) {}
static inline bool screen_power_decide(const input_event_t *ev, bool *wake)
{
    (void)ev; *wake = false; return true;
}
static inline bool screen_power_kick(bool from_isr) { (void)from_isr; return false; }
static inline int  screen_power_get_timeout(uint32_t *seconds) { (void)seconds; return -1; }
static inline int  screen_power_set_timeout(uint32_t seconds) { (void)seconds; return -1; }
static inline bool screen_power_bl_write_allowed(int pin, int level)
{
    (void)pin; (void)level; return true;
}

#endif
