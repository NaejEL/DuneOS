#pragma once

/*
 * What the robot's two LED bars show, pure: the snapshot the interface already reads goes in,
 * at most one render op per bar plus one marker op per bar comes out. No I/O, no allocation,
 * no writable static, no clock but the now_ms it is given. bala_led_dev.c holds the strip and
 * the frame; bala_led_render() applies a plan to a frame through sdk/led.
 *
 * Pixel 0 of a bar is the end nearest the wheels; a bar's marker is its last pixel, the top.
 * The unit has no way to change the motors' state: it only reads it.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bala_ctrl.h"
#include "duneos/led.h"
#include "duneos/led_fx.h"

#define BALA_LED_BARS            2     /* index 0 is the robot's left bar, 1 the right one */
#define BALA_LED_OPS             (2 * BALA_LED_BARS)
#define BALA_LED_LOW_PERCENT     25
#define BALA_LED_LEAN_FULL_DEG   10.0f /* |lean - trim| that fills the tilt gauge */
#define BALA_LED_DRIVE_MIN       0.05f /* |reference| below this is balancing in place */
#define BALA_LED_IDLE_DIM_Q16    6553  /* the idle accent's share of its linear level, 10 % */

/* In precedence order: the lower-numbered state wins when several hold. */
typedef enum {
    BALA_LED_FAULT = 0,
    BALA_LED_FALLEN,
    BALA_LED_WHEEL,
    BALA_LED_CALIB,
    BALA_LED_ARMING,
    BALA_LED_DRIVE,
    BALA_LED_BALANCE,
    BALA_LED_READY,
    BALA_LED_OFF,
    BALA_LED_STATE_COUNT
} bala_led_state_t;

typedef enum {
    BALA_LED_MARKER_NONE = 0,
    BALA_LED_MARKER_BATTERY,
    BALA_LED_MARKER_LOST,
    BALA_LED_MARKER_DRIVER
} bala_led_marker_t;

/* What the remote link says. LISTENING lights nothing. */
typedef enum {
    BALA_LED_REMOTE_NONE = 0,
    BALA_LED_REMOTE_LISTENING,
    BALA_LED_REMOTE_DRIVER,
    BALA_LED_REMOTE_LOST
} bala_led_remote_t;

/* The two bars inside the strip's frame, index 0 the left one. */
typedef struct {
    uint8_t       n;                       /* 0 when the board declares no bars */
    led_segment_t bar[BALA_LED_BARS];
} bala_led_geom_t;

typedef struct {
    bala_mode_t  mode;
    bala_fault_t fault;
    bool  failed, gains_failed, wheel_busy;
    bool  motors_on;                       /* read only: the unit has no way to change it */
    float lean_deg, trim_deg;
    /* -1..1 over v_cmd_max and w_cmd_max; ref_turn > 0 turns right, as bala_cmd's turn does. */
    float ref_speed, ref_turn;
    float arm_frac;                        /* 0..1, the arming timer over its duration */
    bool    battery_valid;
    uint8_t battery_percent;
    bool    battery_discharging;
    bala_led_remote_t remote;
    bool force_gauge;                      /* the tilt gauge whatever the mode (bala leds watch --gauge) */
    led_rgb16_t accent, fg;                /* the system theme's, linear light */
    led_rgb16_t accent_back;               /* bala_led_backward(accent), computed once by the caller */
    const led_palette16_t *gauge_pal;      /* from bala_led_gauge_palette() */
    uint32_t now_ms;
} bala_led_in_t;

typedef struct {
    led_fx_id_t     fx;
    led_fx_params_t p;
    led_segment_t   seg;
} bala_led_op_t;

typedef struct {
    bala_led_state_t  state;
    bala_led_marker_t marker;
    led_fx_id_t       body_fx;
    uint8_t           nbody, nmarker;
    bala_led_op_t     op[BALA_LED_OPS];   /* the bars' bodies, then their markers */
} bala_led_plan_t;

/* Green at the bottom of a bar through amber to red, for the tilt gauge. */
void bala_led_gauge_palette(led_palette16_t *out);

/* The colour half a turn round the OKLCh hue circle (180 degrees) from a system theme's accent
 * (0xRRGGBB), for driving backward; an accent that is no theme's gets the fallback accent's. */
led_rgb16_t bala_led_backward(uint32_t accent_rgb24);

/* 0xRRGGBB (an sRGB theme colour) to linear light. */
led_rgb16_t bala_led_color(uint32_t rgb24);

bala_led_state_t bala_led_classify(const bala_led_in_t *in);
bala_led_marker_t bala_led_marker_of(const bala_led_in_t *in);

/* Fills *plan; the ops point at nothing inside it except the palette the input names. */
void bala_led_plan(const bala_led_geom_t *geom, const bala_led_in_t *in, bala_led_plan_t *plan);

/* The effect state bytes of one bar's body (0 when stateless). */
size_t bala_led_state_bytes(const bala_led_plan_t *plan, unsigned bar);

/* Renders the plan into the frame; state[b] is the effect state of bar b, bala_led_state_bytes()
 * long and cleared by the caller whenever the state or the effect changed. */
void bala_led_render(const bala_led_plan_t *plan, uint32_t now_ms, void *const state[BALA_LED_BARS],
                     led_rgb16_t *frame);

const char *bala_led_state_name(bala_led_state_t s);
const char *bala_led_fx_name(led_fx_id_t fx);
const char *bala_led_marker_name(bala_led_marker_t m);
