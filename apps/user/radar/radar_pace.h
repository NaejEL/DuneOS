#ifndef RADAR_PACE_H
#define RADAR_PACE_H

#include <stdint.h>

/* One FreeRTOS tick at the 100 Hz the boards run: the least a loop must block so
 * the idle task runs and the task watchdog is fed, however slow a frame is. */
#define RADAR_MIN_YIELD_MS 10u

/* How long the main loop waits in select() before its next pass. A frame that
 * outlasts its period leaves next_tick in the past; waiting zero then would make
 * the loop render back to back at priority 2 and starve IDLE0 (TWDT reset). */
static inline uint32_t radar_wait_ms(uint32_t next_tick_ms, uint32_t now_ms)
{
    int32_t dt = (int32_t)(next_tick_ms - now_ms);
    return dt > (int32_t)RADAR_MIN_YIELD_MS ? (uint32_t)dt : RADAR_MIN_YIELD_MS;
}

#endif
