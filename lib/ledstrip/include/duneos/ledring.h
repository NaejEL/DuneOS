#pragma once

/*
 * The LED ring around a rotary encoder (LED-RING-01, ADR 081): where the head sits
 * for an accumulated number of detents, the comet behind it, the flash of a press
 * and when the ring is dark again. Integers only, no clock of its own: every
 * function takes the time it is asked about, so the kernel trigger and the host
 * tests run the same arithmetic (ADR 043).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LEDRING_TAIL          2u
#define LEDRING_FADE_MS       600u
#define LEDRING_FLASH_MS      250u
#define LEDRING_DEFAULT_LEVEL 64u

typedef struct {
    uint16_t size;      /* pixels, at least 2 */
    uint16_t offset;    /* pixel the head sits on when no detent is accumulated */
    uint8_t  ccw;       /* 1: a +1 detent moves the head to decreasing indices */
} ledring_geom_t;

/* level scales the colour (ledstrip_scale8); colour is linear-light PWM. */
typedef struct {
    uint8_t  level;
    uint8_t  r, g, b;
    uint16_t fade_ms;
    uint16_t flash_ms;
} ledring_params_t;

#define LEDRING_F_COMET 0x01u
#define LEDRING_F_FLASH 0x02u

typedef struct {
    uint16_t head;      /* detents accumulated, modulo size */
    int8_t   dir;       /* sign of the last turn */
    uint8_t  flags;
    uint32_t turn_ms;
    uint32_t press_ms;
} ledring_t;

void ledring_params_default(ledring_params_t *p);
void ledring_init(ledring_t *r);

/* Accumulates `delta` detents (+ = clockwise) without starting an effect. */
void ledring_track(ledring_t *r, const ledring_geom_t *g, int32_t delta);
/* Accumulates and, for a non-zero delta, starts the comet at now_ms. */
void ledring_turn(ledring_t *r, const ledring_geom_t *g, int32_t delta, uint32_t now_ms);
void ledring_press(ledring_t *r, uint32_t now_ms);
/* Drops every effect; the head keeps its position. */
void ledring_clear(ledring_t *r);

uint16_t ledring_head_pixel(const ledring_t *r, const ledring_geom_t *g);

/* 256 at age 0, falling linearly to 0 at span_ms and after; 0 when span_ms is 0. */
uint16_t ledring_fade(uint32_t age_ms, uint32_t span_ms);

/* Writes 3 * g->size bytes, R,G,B per pixel: the comet and the flash, per channel the larger. */
void ledring_render(const ledring_t *r, const ledring_geom_t *g, const ledring_params_t *p,
                    uint32_t now_ms, uint8_t *rgb);

/* An effect still has time to run at now_ms. */
bool ledring_active(const ledring_t *r, const ledring_params_t *p, uint32_t now_ms);
/* Clears the flags of the effects that ended, so an old timestamp never reads young. */
void ledring_expire(ledring_t *r, const ledring_params_t *p, uint32_t now_ms);
/* Every byte of rgb[0 .. 3*count) is 0 and no effect is pending. */
bool ledring_dark(const ledring_t *r, const ledring_params_t *p, uint32_t now_ms,
                  const uint8_t *rgb, size_t count);
