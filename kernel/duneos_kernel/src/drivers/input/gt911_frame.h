#pragma once

/*
 * GT911 frame decoder: raw register bytes in, evdev events out (ADR 073).
 *
 * Pure: no bus, no GPIO, no RTOS, so tests/host compiles the shipped file. The
 * driver reads the buffer-status register and the point records that follow it
 * in one transaction and hands the bytes here.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "duneos/input_ioctl.h"

#define GT911_REG_STATUS     0x814E   /* bit 7 buffer ready, bits 0..3 point count */
#define GT911_POINT_BYTES    8        /* track id, x, y, size, reserved            */
#define GT911_MAX_POINTS     5
#define GT911_READ_FIRST     (1 + GT911_POINT_BYTES)
#define GT911_READ_MAX       (1 + GT911_MAX_POINTS * GT911_POINT_BYTES)

/* A frame is BTN_TOUCH, ABS_X, ABS_Y, SYN_REPORT at most. */
#define GT911_FRAME_EVENTS   4

typedef struct {
    uint16_t raw_w;       /* controller range, as it counts */
    uint16_t raw_h;
    bool     swap_xy;     /* applied first */
    bool     mirror_x;    /* then, on the swapped axes */
    bool     mirror_y;
    uint8_t  rot;         /* display.rotation: clockwise quarter turns, 0..3 */
} gt911_xform_t;

typedef struct {
    bool     contact;
    uint8_t  track;       /* the point that started the contact */
    uint16_t x;
    uint16_t y;
} gt911_track_t;

/* swap_xy / mirror_x / mirror_y map controller coordinates to the PANEL-NATIVE
 * frame (480x800 on the Guition), never to a guessed framebuffer orientation.
 * gt911_panel_to_display() is the separate second step: the inverse of the
 * display's rotation (lib/fb_xform, display.rotation), so events and
 * INPUT_GET_ABSINFO live in the /dev/fb0 frame apps draw in. Rotation 0 (the
 * Guition held portrait) is the identity. */
void gt911_panel_to_display(const gt911_xform_t *xf, uint16_t *x, uint16_t *y);
void gt911_display_size(const gt911_xform_t *xf, uint16_t *w, uint16_t *h);

/* The panel-native size: raw_w x raw_h, swapped when swap_xy is set. ABS_X is
 * 0..w-1 and ABS_Y 0..h-1. */
void gt911_xform_out_size(const gt911_xform_t *xf, uint16_t *w, uint16_t *h);
void gt911_xform_apply(const gt911_xform_t *xf, uint16_t raw_x, uint16_t raw_y,
                       uint16_t *x, uint16_t *y);

/* How many bytes of 0x814E.. the read must cover for this status byte: the
 * first read is GT911_READ_FIRST, and a count above 1 needs the rest. */
size_t gt911_frame_bytes(uint8_t status);

/* Decodes one read. Returns the number of events written to `out` (at most
 * GT911_FRAME_EVENTS). *clear is true whenever the buffer-ready bit was set:
 * the caller must then write 0 to GT911_REG_STATUS or the controller stops
 * reporting. */
int gt911_frame_decode(gt911_track_t *st, const gt911_xform_t *xf,
                       const uint8_t *buf, size_t len,
                       input_event_t *out, bool *clear);
