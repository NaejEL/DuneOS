#pragma once

#include <stdint.h>

#include "touch_point.h"

/* What every touch controller's driver shares: its bus and its events. */

/* 0 or -errno. Boot context. */
int touch_bus_init(void);

/* Write then read, either length 0. 0 or -EIO. */
int touch_transfer(uint8_t addr, uint8_t *tx, uint16_t tx_len, uint8_t *rx, uint16_t rx_len);

/* The finger as the controller sees it, in its own axes: turned to the screen's, then what changed since the last
 * call goes to /dev/input/event0. */
void touch_report(touch_point_t p);

bool touch_is_down(void);
