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

/* ADR 067: the display wake lock and the panel switch the deep-sleep path uses
 * (it does not touch the idle state). */
void screen_power_set_display_lock(bool held);
void screen_power_panel_off(void);
/* The panel is off. Call with drv_input's ring lock held, like decide. */
bool screen_power_is_off(void);
/* Same answer, taking the ring lock itself, for a caller that does not hold it. */
bool screen_power_query_off(void);

#else

static inline void screen_power_init(void) {}
static inline bool screen_power_decide(const input_event_t *ev, bool *wake)
{
    (void)ev; *wake = false; return true;
}
static inline bool screen_power_kick(bool from_isr) { (void)from_isr; return false; }
static inline int  screen_power_get_timeout(uint32_t *seconds) { (void)seconds; return -1; }
static inline int  screen_power_set_timeout(uint32_t seconds) { (void)seconds; return -1; }
static inline void screen_power_set_display_lock(bool held) { (void)held; }
static inline bool screen_power_is_off(void) { return false; }
static inline bool screen_power_query_off(void) { return false; }
static inline void screen_power_panel_off(void) {}

#endif
