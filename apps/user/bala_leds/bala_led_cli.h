#pragma once

/*
 * The headless LED modes, which never enable the motors and have no way to:
 *
 *   bala_leds demo [--hold <ms>]
 *       Walks the nine body states and the three markers with synthetic inputs, each for
 *       --hold (default 3000 ms), one line per state, and opens no I2C bus.
 *   bala_leds watch <seconds> [--off] [--gauge]
 *       Runs the real control thread with the motors disabled and shows the live state on the
 *       bars. --off lights nothing; --gauge shows the tilt gauge whatever the mode.
 *
 * Both return 0, 2 for a bad argument, 1 when the hardware cannot be used.
 */

#include <signal.h>
#include <stdbool.h>
#include <stdint.h>

#include "../bala/bala_cli.h"
#include "../bala/bala_conf.h"
#include "../bala/bala_hw.h"
#include "../bala/bala_led_dev.h"
#include "../bala/bala_led_snap.h"
#include "../bala/bala_run.h"

typedef struct {
    bala_led_geom_t geom;
    led_rgb16_t     accent, fg, back;
    bala_led_dev_t *dev;                         /* NULL: the lines are printed, nothing is lit */
    void          (*battery)(bala_led_in_t *in); /* fills the battery fields; may be NULL */
    const volatile sig_atomic_t *stop;           /* set by SIGTERM/SIGINT: the mode ends in order; may be NULL */
} bala_led_cli_t;

typedef struct {
    void *ctx;
    uint32_t (*now_ms)(void *ctx);
    void     (*sleep_ms)(void *ctx, unsigned ms);
} bala_led_clock_t;

#define BALA_LED_USAGE "usage: bala_leds demo [--hold <ms>] | bala_leds watch <seconds> [--off] [--gauge]"
#define BALA_LED_DEMO_STEPS 12

int bala_led_cli_demo(const bala_led_cli_t *c, const bala_led_clock_t *clk, int argc, char **argv,
                      bala_out_fn out, void *octx);

/* `hw` is open and its base already zeroed; `run` is storage for the control thread. */
int bala_led_cli_watch(const bala_led_cli_t *c, bala_run_t *run, bala_hw_t *hw, const bala_conf_t *conf,
                       int argc, char **argv, bala_out_fn out, void *octx);

/* The synthetic input of demo step 0..BALA_LED_DEMO_STEPS-1 (nine body states, then three markers). */
void bala_led_demo_input(unsigned step, bala_led_in_t *in);
