#pragma once

/*
 * libgame — a tiny game-loop helper for DuneOS apps.
 *
 * The one thing arcade games need that the regular apps don't: a *cadenced,
 * non-blocking* loop — advance the world on a fixed tick (gravity, snake step)
 * while staying instantly responsive to input. game_wait() does both with a
 * single select() that sleeps until the next tick but wakes early on input.
 *
 * Input arrives as intents (<duneos/input.h>), never as raw key codes, so one
 * .dap plays on a keyboard and on a rotary board alike. What an intent means
 * to a game is decided in <duneos/game_intents.h>, branching on gm.keyboard.
 *
 *   game_t gm;
 *   if (game_open(&gm) != 0) duneos_exit(10);
 *   for (;;) {
 *       uint8_t intent;
 *       switch (game_wait(&gm, period_ms, &intent)) {
 *       case GAME_INTENT: handle(intent); break;  // one INPUT_INTENT_*
 *       case GAME_TICK:   step(); render(&gm); break;
 *       case GAME_QUIT:   goto done;              // input gone
 *       }
 *   }
 *
 * Rendering is plain libgfx (game_cell() helps for grid games); game_over()
 * draws a centred end screen and waits for a choice, game_pause() a pause
 * screen.
 *
 * game_open() opts out of the double-click ALT latch (alt_latch_off in
 * <duneos/input.h>): every knob click reaches the game, so two quick clicks
 * rotate a tetris piece twice instead of latching the wheel.
 *
 * game_t embeds the input state and its topology (a few hundred bytes): keep
 * it file-scope or on the stack of a spawned app (heap_size in the manifest).
 */

#include <stdbool.h>
#include <stdint.h>
#include "duneos/gfx.h"
#include "duneos/ui.h"
#include "duneos/input.h"
#include "duneos/game_intents.h"

typedef struct {
    gfx_ctx_t      *gfx;
    ui_t           *ui;
    duneos_input_t  in;
    const input_topology_t *topo;   /* &in.topo — for hint labels */
    bool            keyboard;       /* duneos_input_has_keyboard(topo) */
    uint16_t        w, h;
    uint32_t        next_tick_ms;   /* internal */
    duneos_intent_t pend[INPUT_INTENT_BATCH_MAX];   /* internal */
    uint8_t         npend, ipend;                   /* internal */
} game_t;

typedef enum { GAME_INTENT, GAME_TICK, GAME_QUIT } game_event_t;

/* Open the display (STREAM), a ui context and the input device with its
 * topology. 0 / -1. */
int  game_open(game_t *gm);

/* Same with an explicit drawing mode (GFX_MODE_AUTO: draw a frame through
 * gfx_frame, GFX-AUTO-01). The spawned app's heap_size must cover the band
 * buffer (GFX_BAND_BYTES). */
int  game_open_mode(game_t *gm, gfx_mode_t mode);
void game_close(game_t *gm);

/* Milliseconds from the monotonic clock. */
uint32_t game_now_ms(void);

/* Block until the next tick (period_ms from the previous tick) or an intent.
 * Returns GAME_INTENT with *intent set to one INPUT_INTENT_*, GAME_TICK, or
 * GAME_QUIT. One intent per call: when one input event translates to several
 * (a fast spin of N notches), the rest are returned by the following calls,
 * before any new read and before the next tick, so N notches are N actions
 * (bounded by INPUT_INTENT_BATCH_MAX). period_ms may change between calls
 * (variable speed). */
game_event_t game_wait(game_t *gm, uint32_t period_ms, uint8_t *intent);

/* Fill the screen with one colour (libgfx passthrough). */
void game_clear(game_t *gm, uint16_t color);

/* Draw grid cell (gx,gy) of `px` pixels at origin (ox,oy), with a 1px gap so
 * cells read as a grid. */
void game_cell(game_t *gm, int ox, int oy, int gx, int gy, int px, uint16_t color);

/* Same as game_cell but onto any gfx context — pass an offscreen canvas
 * (gfx_canvas_new) to compose a whole region in RAM and present it flicker-free,
 * or gm->gfx to draw a single cell straight to the display (incremental update).
 * Drawing per-cell straight to a STREAM display is itself flicker-free: an 8x8
 * rect is one tiny atomic SPI write, so games that only touch a few cells per
 * tick (snake) need no canvas at all — just redraw the cells that changed.
 * On a board with a kernel framebuffer (/dev/fb0) STREAM draws reach the panel
 * only through gfx_region()/gfx_flush(): call one after drawing. */
void game_cell_at(gfx_ctx_t *g, int ox, int oy, int gx, int gy, int px, uint16_t color);

/* Centred "Game Over" style overlay (title + score line), then block until
 * game_end_choice() decides. Intents still pending from play are discarded
 * first. Returns GAME_CHOICE_RESTART or GAME_CHOICE_QUIT (also when input is
 * gone). Keyboard: "any key" restarts, Esc quits, as before INPUT-03c. Wheel
 * board: the hint names its controls through duneos_input_intent_label(). */
game_choice_t game_over(game_t *gm, const char *title, int score);

/* Pause overlay naming its controls, then block until game_pause_choice()
 * decides: GAME_CHOICE_RESUME or GAME_CHOICE_QUIT. The world does not advance
 * meanwhile, and the tick is re-armed a full period after resuming. The
 * caller repaints the whole screen on resume. */
game_choice_t game_pause(game_t *gm);
