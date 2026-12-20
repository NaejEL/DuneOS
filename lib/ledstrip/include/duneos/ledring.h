#pragma once

/*
 * The LED ring around a rotary encoder (LED-RING-01, ADR 081): where the head sits
 * for an accumulated number of detents, how fast the knob turns, what each mode
 * draws for that state, and when the ring is dark again. Integers only, no clock of
 * its own: every function takes the time it is asked about, so the kernel trigger,
 * the host tests and ledbench run the same arithmetic (ADR 043). Colours come from
 * lib/ledfx, the engine sdk/led shares with the apps.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "duneos/led.h"
#include "duneos/led_fx.h"
#include "duneos/ledstrip.h"

#define LEDRING_MAX           16u
#define LEDRING_TAIL          2u
#define LEDRING_FADE_MS       600u
#define LEDRING_FLASH_MS      250u
#define LEDRING_DEFAULT_LEVEL 64u
/* A gauge goes from empty to full in this many detents. */
#define LEDRING_GAUGE_DETENTS 16u
/* Bytes of effect state an ambient effect may need on a LEDRING_MAX ring. */
#define LEDRING_FX_STATE_MAX  64u

#define LEDRING_MODE_NONE    0u
#define LEDRING_MODE_COMET   1u
#define LEDRING_MODE_WHEEL   2u
#define LEDRING_MODE_GAUGE   3u
#define LEDRING_MODE_RAINBOW 4u
#define LEDRING_MODE_AMBIENT 5u
#define LEDRING_MODE_COUNT   6u

typedef struct {
    uint16_t size;      /* pixels, 2 .. LEDRING_MAX */
    uint16_t offset;    /* pixel the head sits on when no detent is accumulated */
    uint8_t  ccw;       /* 1: a +1 detent moves the head to decreasing indices */
} ledring_geom_t;

typedef struct {
    uint8_t         mode;
    uint8_t         fx;         /* led_fx_id_t, ambient only */
    uint8_t         speed;
    uint8_t         intensity;
    uint8_t         level;      /* peak, 0..255 of the palette's colour */
    uint16_t        fade_ms;
    uint16_t        flash_ms;
    led_palette16_t pal;        /* linear light */
} ledring_params_t;

#define LEDRING_F_TURN  0x01u
#define LEDRING_F_PRESS 0x02u

typedef struct {
    uint16_t head;      /* detents accumulated, modulo size */
    int8_t   dir;       /* sign of the last turn */
    uint8_t  flags;
    uint16_t vel;       /* detents per 100 ms in 1/16, as of the last turn */
    uint16_t gauge;     /* 0 .. size * 256, 256 per lit pixel */
    uint32_t phase;     /* every detent ever turned, wrapping */
    uint32_t turn_ms;
    uint32_t press_ms;
} ledring_t;

/* Comet on a white palette at LEDRING_DEFAULT_LEVEL. */
void ledring_params_default(ledring_params_t *p);
void ledring_init(ledring_t *r, const ledring_geom_t *g);

/* Accumulates `delta` detents (+ = clockwise) without starting an effect. */
void ledring_track(ledring_t *r, const ledring_geom_t *g, int32_t delta);
/* Accumulates and, for a non-zero delta, starts the turn effect at now_ms. */
void ledring_turn(ledring_t *r, const ledring_geom_t *g, int32_t delta, uint32_t now_ms);
void ledring_press(ledring_t *r, uint32_t now_ms);
/* Drops every effect; the head and the gauge keep their position. */
void ledring_clear(ledring_t *r);

/* The pixel `steps` detents clockwise of the offset, in board order. */
uint16_t ledring_pixel(const ledring_geom_t *g, uint32_t steps);
uint16_t ledring_head_pixel(const ledring_t *r, const ledring_geom_t *g);

/* 256 at age 0, falling linearly to 0 at span_ms and after; 0 when span_ms is 0. */
uint16_t ledring_fade(uint32_t age_ms, uint32_t span_ms);
/* How long a turn effect of the mode stays visible. */
uint32_t ledring_span_ms(const ledring_params_t *p);
/* Tail pixels behind the head of a comet at now_ms. */
uint32_t ledring_tail(const ledring_t *r, const ledring_geom_t *g, const ledring_params_t *p,
                      uint32_t now_ms);

/* Writes 3 * g->size bytes, R,G,B per pixel, linear PWM at the palette's level.
 * `fx_state` is led_fx_state_size() bytes for an ambient mode, else unused. */
void ledring_render(const ledring_t *r, const ledring_geom_t *g, const ledring_params_t *p,
                    uint32_t now_ms, void *fx_state, uint8_t *rgb);

/* An effect still has time to run at now_ms (an ambient mode always has). */
bool ledring_active(const ledring_t *r, const ledring_params_t *p, uint32_t now_ms);
/* Clears the flags of the effects that ended, so an old timestamp never reads young. */
void ledring_expire(ledring_t *r, const ledring_params_t *p, uint32_t now_ms);
/* Every byte of rgb[0 .. 3*count) is 0 and no effect is pending. */
bool ledring_dark(const ledring_t *r, const ledring_params_t *p, uint32_t now_ms,
                  const uint8_t *rgb, size_t count);

/* The theme palette skips colours whose luma (0..255) is below this: too dark to show. */
#define LEDRING_LUMA_FLOOR 40

/* Of `n` theme colours (accent, vif, categories, in that order) the ones an LED can show, each
 * once, in order: at most `max`, and at least two when max allows (white, then a warm white,
 * make up for a theme with fewer). Returns how many were written. */
size_t ledring_theme_stops(const uint32_t *colours, size_t n, uint32_t *out, size_t max);

/* The 16-entry palette of a theme's colours: ledring_theme_stops, then the OKLab gradient of
 * what it kept (lib/ledfx). Not called by the kernel: dbt builds every theme's palette at build
 * time (tools/dbt/board_facts.py ledring_theme_palettes) and the kernel holds the table;
 * tests/host/test_led_ring_policy.c compares the table with this, entry for entry. */
void ledring_theme_palette(led_palette16_t *out, const uint32_t *colours, size_t n);

/* One theme's palette in the build-time table: 16 entries of R,G,B, 16-bit linear. */
#define LEDRING_PAL_WORDS 48u

/* The palette a SET_TRIGGER request names: its raw entries, the OKLab gradient of its sRGB
 * stops (spread over entries 0..240), a built-in, or row `pal_arg` of the build-time theme
 * table `themes` (`nthemes` rows). 0, or -EINVAL for a source, a stop count, a built-in id or a
 * theme row out of range. */
int ledring_palette_resolve(led_palette16_t *out, const duneos_ledstrip_trigger_t *t,
                            const uint16_t (*themes)[LEDRING_PAL_WORDS], size_t nthemes);

/* 0, or -EINVAL for a mode, an effect or a state size the ring cannot run. */
int ledring_params_check(const ledring_params_t *p, const ledring_geom_t *g);
