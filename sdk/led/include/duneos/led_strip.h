#pragma once

/*
 * Device glue (LED-01): open /dev/ledstrip<N>, read what the board says about the
 * strip, and show a linear 16-bit frame at a bounded frame rate. No allocation:
 * the handle carries the output buffer.
 */

#include "duneos/led.h"
#include "duneos/ledstrip.h"

/* Pixels the handle's buffer holds; define before including to change it. A
 * strip with more pixels is refused by led_strip_open() with -E2BIG. */
#ifndef LED_STRIP_MAX_PIXELS
#define LED_STRIP_MAX_PIXELS 256
#endif

#define LED_STRIP_DEFAULT_FPS 60u

typedef struct {
    int fd;
    duneos_ledstrip_info_t info;
    uint16_t brightness16;       /* global brightness, 65535 = full */
    uint8_t dither;              /* 0 rounds to the nearest byte, anything else dithers */
    uint32_t interval_q8;        /* minimum time between frames, in 1/256 ms */
    uint64_t credit_q8;
    uint32_t last_seen_ms;
    uint32_t frame;              /* frames written: the dither phase */
    uint8_t has_written;
    uint8_t out[3 * LED_STRIP_MAX_PIXELS];
} led_strip_t;

/* Opens `path` for writing and reads LEDSTRIP_GET_INFO. 0, or -errno. */
int led_strip_open(const char *path, led_strip_t *strip);
/* Takes an already open fd and its info (a strip over a pipe, in a test). */
int led_strip_attach(led_strip_t *strip, int fd, const duneos_ledstrip_info_t *info);
/* Frames per second at most; 0 lifts the cap. The default is LED_STRIP_DEFAULT_FPS. */
void led_strip_set_fps(led_strip_t *strip, unsigned fps);
/* Asks the kernel again: the cap scale and estimate of the last frame. */
int led_strip_refresh(led_strip_t *strip);
/*
 * frame16 holds info.count pixels. Runs led_output() and writes the frame unless
 * the cap says it is too soon: returns 0 when written, 1 when skipped, -errno on
 * a write error. now_ms is any monotonic millisecond clock.
 */
int led_strip_show(led_strip_t *strip, const led_rgb16_t *frame16, uint32_t now_ms);
/* Closes the fd; the kernel blanks the strip. */
int led_strip_close(led_strip_t *strip);
