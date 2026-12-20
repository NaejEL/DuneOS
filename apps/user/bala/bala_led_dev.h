#pragma once

/*
 * The LED bars' device side: holds /dev/ledstrip0 for the run, turns a plan into a frame and
 * writes it at most 25 times a second. Called from the interface's task only, never from the
 * control thread. It does not use sdk/led's led_strip_t: that one is compiled once with room
 * for 256 pixels, and a 16-pixel handle from this file would be overrun by its memset.
 *
 * The strip is opened once and kept; every way out of the app closes it (the kernel then sends
 * the black frame). A busy node is retried every two seconds, a missing or too large one never.
 */

#include <stdbool.h>
#include <stdint.h>

#include "bala_led.h"
#include "duneos/ledstrip.h"

#define BALA_LED_PIXELS_MAX 16
#define BALA_LED_FRAME_MS   40u       /* 25 frames a second */
#define BALA_LED_RETRY_MS   2000u
#define BALA_LED_FX_STATE_WORDS (LED_FX_STATE_HDR_BYTES / 4u)

/* Opens the node and reads its info: 0, or -errno (-E2BIG when it has more than
 * BALA_LED_PIXELS_MAX pixels). */
typedef int (*bala_led_open_fn)(const char *path, int *fd, duneos_ledstrip_info_t *info);
int bala_led_open_node(const char *path, int *fd, duneos_ledstrip_info_t *info);

typedef struct {
    bala_led_geom_t   geom;
    bala_led_open_fn  open_fn;
    const char       *path;
    int       fd;
    bool      held, disabled, busy_notice, busy_seen;
    bool      has_frame;
    uint32_t  next_try_ms, next_frame_ms;
    uint16_t  brightness16, count;
    uint32_t  frames;                 /* frames written: the dither phase */
    uint32_t  writes;
    bala_led_state_t state;
    bool      state_known;
    led_palette16_t pal;
    uint32_t  fx_state[BALA_LED_BARS][BALA_LED_FX_STATE_WORDS];
    led_rgb16_t frame[BALA_LED_PIXELS_MAX];
    uint8_t   out[3 * BALA_LED_PIXELS_MAX];
} bala_led_dev_t;

/* The only stateful effect of the bars is LED_FX_LEVEL, whose state is the bare header: if sdk/led's
 * state grows, LED_FX_STATE_HDR_BYTES follows (led_fx.c asserts it) and this stops compiling. */
_Static_assert(sizeof(((bala_led_dev_t *)0)->fx_state[0]) >= LED_FX_STATE_HDR_BYTES,
               "the per-bar effect state is smaller than sdk/led's");

/* `enabled` false (bala.conf `leds = 0`) or a board with no bars: the node is never opened. */
void bala_led_dev_init(bala_led_dev_t *d, const bala_led_geom_t *geom, bool enabled, int brightness_pct,
                       bala_led_open_fn open_fn, const char *path);

/* A node already open (a pipe, in a test). 0, or -E2BIG. */
int  bala_led_dev_attach(bala_led_dev_t *d, int fd, const duneos_ledstrip_info_t *info);

/* Opens the node if it is due: at start, then every BALA_LED_RETRY_MS while it is busy. */
void bala_led_dev_open(bala_led_dev_t *d, uint32_t now_ms);

/* Renders and writes one frame when one is due. 0 written, 1 nothing due or no strip,
 * -errno when the write failed (the strip is then released and retried). */
int  bala_led_dev_tick(bala_led_dev_t *d, const bala_led_in_t *in, uint32_t now_ms);

/* Milliseconds the interface may wait before the next frame or retry is due, at most cap_ms. */
uint32_t bala_led_dev_wait_ms(const bala_led_dev_t *d, uint32_t now_ms, uint32_t cap_ms);

/* True once, the first time the node was found busy. */
bool bala_led_dev_busy_notice(bala_led_dev_t *d);

bool bala_led_dev_held(const bala_led_dev_t *d);

/* Closes the node; safe when it is not held. */
void bala_led_dev_close(bala_led_dev_t *d);

/* 1..100 percent to the 16-bit brightness the output stage takes. */
uint16_t bala_led_brightness16(int pct);
