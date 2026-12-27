#pragma once

/* Between the files that replace parts of lwIP (lwip_timers.c, lwip_acd.c). On lwIP's thread. */

#include <stdbool.h>

/* An address is being checked: acd_tmr() has something to do. */
bool lwip_acd_busy(void);
