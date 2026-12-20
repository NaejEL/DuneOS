#pragma once

/*
 * LED effect engine (LED-01). An effect renders one segment of a linear 16-bit
 * frame from (now_ms, params, state). Several segments render into one frame.
 * Effects are compositions of the led_* primitives and hold no table.
 *
 * Stateful effects (twinkle, sparkle, fire, meteor, level) advance in fixed
 * LED_FX_STEP_MS steps of their own clock, so the result does not depend on the
 * frame rate. Their state is a caller buffer of led_fx_state_size() bytes, aligned
 * to 4, cleared by led_fx_reset(). Stateless effects ignore it (it may be NULL).
 */

#include "duneos/led.h"

#define LED_FX_STEP_MS 20u

typedef enum {
    LED_FX_SOLID = 0,
    LED_FX_BREATHE,
    LED_FX_BLINK,
    LED_FX_RAINBOW,
    LED_FX_RAINBOW_CYCLE,
    LED_FX_WIPE,
    LED_FX_THEATER_CHASE,
    LED_FX_SCANNER,
    LED_FX_COMET,
    LED_FX_TWINKLE,
    LED_FX_SPARKLE,
    LED_FX_FIRE,
    LED_FX_METEOR,
    LED_FX_GRADIENT,
    LED_FX_PALETTE_FLOW,
    LED_FX_LEVEL,
    LED_FX_STATUS,
    LED_FX_COUNT,
} led_fx_id_t;

typedef enum {
    LED_STATUS_OFF = 0,
    LED_STATUS_OK,      /* steady green */
    LED_STATUS_BUSY,    /* breathing blue */
    LED_STATUS_WARN,    /* amber, blinking at 1 Hz */
    LED_STATUS_ERROR,   /* red, blinking at 2 Hz */
} led_status_t;

/* Bytes of the state header every stateful effect starts with; led_fx_state_size() of
 * LED_FX_LEVEL is exactly this. For an app that sizes a state buffer at compile time. */
#define LED_FX_STATE_HDR_BYTES 16u

/*
 * Effect subset. An app that renders only a few effects compiles led_fx.c from a file of its
 * own that defines LED_FX_SUBSET as a bit mask of (1u << LED_FX_xxx) before including it:
 * led_fx_render() then dispatches only those effects and the linker drops the rest. Without
 * the macro nothing changes. A render of an effect outside the mask draws nothing.
 *
 * A subset object is smaller and not pixel-identical: breathe uses a smoothstep instead of
 * led_sin16, level reads its palette by an 8-bit interpolation without led_palette16_get16's
 * brightness scaling, status takes constant linear colours instead of the sRGB table, and
 * led_fx_period_ms() is 0 for every effect but breathe. See docs/dev/sdk/led.md.
 */

/* The status effect uses color[0] instead of its own colour. */
#define LED_FX_COLOR_OVERRIDE 0x01u

typedef struct {
    uint16_t start;     /* first pixel of the frame the segment covers */
    uint16_t len;
    uint8_t reverse;    /* the effect's pixel 0 is the segment's last */
} led_segment_t;

typedef struct {
    uint8_t speed;                  /* 0 slowest .. 255 fastest */
    uint8_t intensity;              /* meaning per effect, see docs/dev/sdk/led.md */
    uint8_t ncolors;                /* colours the gradient uses: 2 or 3 */
    uint8_t flags;                  /* LED_FX_COLOR_OVERRIDE */
    const led_palette16_t *palette; /* NULL: the effect falls back to color[] */
    led_rgb16_t color[3];           /* linear light */
    uint32_t seed;
    uint16_t arg;                   /* level: 0..65535; status: led_status_t; gradient: offset / 256 px */
    led_space_t space;              /* gradient */
    led_hue_dir_t dir;              /* gradient */
} led_fx_params_t;

/* speed 128, intensity 128, white on black, two colours, OKLab, shortest hue. */
void led_fx_params_default(led_fx_params_t *p);

/* Bytes of state a segment of len pixels needs (a multiple of 4; 0 if stateless). */
size_t led_fx_state_size(led_fx_id_t fx, uint16_t len);
/* Clears state for a fresh start; the first render seeds it from p->seed. */
void led_fx_reset(led_fx_id_t fx, void *state, uint16_t len);
/* Period of a periodic effect at a speed, 0 for the others. Shorter as speed rises. */
uint32_t led_fx_period_ms(led_fx_id_t fx, uint8_t speed);
/* 1 when the effect keeps state. */
int led_fx_is_stateful(led_fx_id_t fx);

/* Renders seg of frame. Writes exactly frame[seg->start, seg->start + seg->len). */
void led_fx_render(led_fx_id_t fx, const led_segment_t *seg, const led_fx_params_t *p,
                   uint32_t now_ms, void *state, led_rgb16_t *frame);

/* Colour of the heat ramp at heat 0..255 (the built-in heat palette). */
led_rgb16_t led_fx_heat_color(uint8_t heat);
