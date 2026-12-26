#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "duneos/input_ioctl.h"

/* From a touch controller's registers to input events. Pure, host-tested. */

typedef struct {
    bool     down;
    uint16_t x, y;
} touch_point_t;

/* Registers 0x02..0x06 of a FocalTech FT6x36: the number of fingers, then the first one.
 * `down` false with a finger count the chip cannot report (it reads 0xFF while it starts). */
touch_point_t ft6x36_parse(const uint8_t r[5]);

/* The first bytes of a Hynitron CST3530 report: the number of fingers at 3, then the first finger (x and y low bytes,
 * strength, both high bits, what it does: 0 when it leaves). */
#define CST3530_REPORT_BYTES 9
touch_point_t cst3530_parse(const uint8_t r[CST3530_REPORT_BYTES]);

/* The point on a w x h screen shown `turns` quarter turns clockwise from the controller's own
 * axes. Clamped: a finger on the bezel reads past the edge. */
touch_point_t touch_to_screen(touch_point_t p, uint16_t w, uint16_t h, unsigned turns);

/* A reader slower than the finger must not fill the ring with positions: the newest pending
 * position replaces the previous one. The first after a press always stays, or a quick swipe
 * would read as a tap. True when `ev` took the place of a pending event. */
bool touch_coalesce(input_event_t *ring, int size, int head, int tail, const input_event_t *ev);
