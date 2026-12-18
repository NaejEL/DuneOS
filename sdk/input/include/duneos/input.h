#pragma once

/*
 * DuneOS SDK — libinput: events to intents.
 *
 * One .dap navigates a CardPuter (keyboard matrix), a T-Embed (rotary + two
 * buttons) and a touchscreen board (Guition, ADR 073), with no per-board source
 * edit. The
 * board says what its hardware can express through ioctl(INPUT_GET_TOPOLOGY);
 * this library turns the events it emits into the ten intents the sdk/ui
 * widgets dispatch on. Same shape as display portability: the geometry is
 * queried at runtime, never compiled in.
 *
 * ---------------------------------------------------------------------------
 * LIMITATION — this layer is opt-in. These still read /dev/input/event0 and
 * switch on KEY_* codes directly, each for a stated reason (INPUT-03, ADR 042):
 *
 *   bin/input      raw diagnostic, by design: it prints events, not intents.
 *                  It already works on a rotary board (it prints the wheel's
 *                  INPUT_EV_REL and the side key's KEY_ESC ends it). No marker.
 *   g_shell        free-text command entry with Tab completion and history,
 *                  keyboard-only by design. Its manifest declares
 *                  requires: {keyboard: true} (REQ-02), so the launcher marks
 *                  it on a board without a keyboard.
 *
 * btn_gpio and kb_iomatrix also open the device, but only to inject — they are
 * producers, not readers.
 *
 * Migrated: launcher, waves, wifi (INPUT-02), files, drview, radar (INPUT-03a),
 * i2cscope (INPUT-03b: hex prompts through ui_text_entry and the vkbd), snake
 * and tetris through sdk/game (INPUT-03c, which reversed the "2-D control
 * is not expressible as intents" ruling and set alt_latch_off), plus settings,
 * subghz_scan and test_requires_psram, which were written on intents. wifi
 * shows the full pattern: every action it has is reachable by intents alone;
 * what a keyboard does with a letter (r/d/f), a board without
 * one does through INPUT_INTENT_MENU and the action menu in
 * <duneos/ui_action_menu.h>; hints name controls through
 * duneos_input_intent_label() below, never a hard-coded key name.
 *
 * A raw reader on a board whose only input is a rotary receives INPUT_EV_REL
 * events it does not read, and appears frozen. An app becomes portable by
 * reading intents through this header; nothing else makes it portable, and no
 * kernel change will (drv_input stays evdev-faithful, ADR 019, so the raw
 * rotary delta ui_wave needs survives).
 *
 * Touch (ADR 073): a board whose topology carries INPUT_TOPO_TOUCH emits
 * BTN_TOUCH / ABS_X / ABS_Y / SYN_REPORT frames. The core turns them into
 * gesture intents (tap VALIDATE, hold MENU, vertical drag PREV/NEXT, horizontal
 * drag ALT_PREV/ALT_NEXT, left-edge swipe BACK), so an intent-only app works
 * untouched, and into pointer samples (duneos_pointer_t) for an app that
 * hit-tests, such as a grid front. A pointer app sets touch_gestures_off to
 * keep only the edge BACK. The thresholds scale with the ABS ranges and are
 * listed at INPUT_TOUCH_* below.
 *
 * An app with no second axis keeps its wheel on its primary function while the
 * double-click ALT latch is set: the ALT pair from a board without a keyboard
 * is that latched wheel, never Left/Right (files, drview and radar decide this
 * with duneos_input_has_keyboard()).
 * ---------------------------------------------------------------------------
 *
 * Two units, separable on purpose:
 *
 *   libinput.c     the translation core. Pure: topology + state + event in,
 *                  intents out. No fd, no allocation, no FreeRTOS, no
 *                  ESP-IDF — so it is host-compiled and host-tested.
 *   libinput_fd.c  a thin wrapper that opens the device, asks for the
 *                  topology and runs read() through the core.
 *
 * An app that only needs translation (a test, a replay tool) links the first.
 *
 * Usage:
 *   duneos_input_t in;
 *   if (duneos_input_open(&in) != 0) duneos_exit(11);
 *   duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
 *   int n = duneos_input_read(&in, it, INPUT_INTENT_BATCH_MAX);
 *   for (int i = 0; i < n; i++)
 *       switch (ui_carousel_intent(&car, &it[i])) { ... }
 */

#include <stdint.h>
#include <stdbool.h>
#include <sys/select.h>

#include "duneos/input_ioctl.h"

/*
 * Translation state. CALLER-OWNED and never file-scope BSS in a captured app:
 * static BSS lives in the app's heap pool, outside the shell slot's bounds, and
 * api_read's pointer validation rejects it (CLAUDE.md). Put it on the stack or
 * in a struct the app already owns, and zero it before the first call.
 */
/* Touch gestures (ADR 073). Fixed fractions of the ABS ranges, so the same
 * gesture is the same fraction of the screen on every panel; the figures for a
 * 480x800 range are in the comments. */
#define INPUT_TOUCH_HOLD_MS         600   /* hold becomes MENU                         */
#define INPUT_TOUCH_SLOP_DIV        25    /* slop = min(w,h)/25            (19 px)     */
#define INPUT_TOUCH_HSTEP_DIV       10    /* one ALT intent per short/10   (48 px)     */
#define INPUT_TOUCH_VSTEP_DIV       10    /* one PREV/NEXT per short/10    (48 px)     */
#define INPUT_TOUCH_EDGE_BAND_PCT   6     /* left edge band, % of short    (29 px)     */
#define INPUT_TOUCH_EDGE_TRAVEL_PCT 15    /* edge swipe travel, % of short (72 px)     */

/* One pointer sample, assembled at SYN_REPORT. x and y are in the ABS ranges. */
enum {
    DUNEOS_POINTER_NONE = 0,
    DUNEOS_POINTER_DOWN,     /* first frame of a contact                    */
    DUNEOS_POINTER_MOVE,     /* a frame that changed x or y                 */
    DUNEOS_POINTER_UP,       /* release                                     */
    DUNEOS_POINTER_CANCEL,   /* a new contact began before this one released */
};

typedef struct {
    uint8_t  phase;          /* DUNEOS_POINTER_* */
    int32_t  x;
    int32_t  y;
    uint32_t time_ms;
} duneos_pointer_t;

typedef struct {
    int32_t  x_min, y_min;
    int32_t  w, h;           /* range sizes; 0 until duneos_input_set_abs() */
    int32_t  x, y;           /* latest ABS values */
    int32_t  down_x, down_y;
    uint32_t down_ms;
    int32_t  v_steps, h_steps;
    bool     open;           /* a contact is between DOWN and UP */
    bool     pend_down, pend_up, moved;
    uint8_t  axis;           /* 0 unlocked, 1 vertical, 2 horizontal */
    bool     hold_sent, edge_start, back_sent;
} duneos_touch_state_t;

typedef struct {
    int32_t  accum[INPUT_MAP_MAX_AXES];  /* signed counts not yet a step */
    uint16_t held_code;
    uint32_t held_since_ms;
    bool     held_active;
    bool     held_long_sent;             /* long intent already emitted */

    /* Rotary ALT mode. A board whose only navigation is a single wheel reaches
     * the primary pair (PREV/NEXT) and nothing else; the second axis a widget
     * like ui_wave wants (ALT_PREV/ALT_NEXT) is physically unreachable. A
     * double-click of VALIDATE toggles this latch, and while it is set the axis
     * emits the ALT pair instead — the same role the CardPuter's Fn/Shift latch
     * plays for its keyboard, reached by a gesture a rotary board does have.
     * Only armed on a board that declares an axis (topo->n_axes > 0), so a
     * keyboard board that already reaches ALT through its arrows is untouched. */
    uint32_t validate_last_ms;           /* previous VALIDATE press, for the gap */
    bool     alt_latched;                /* PREV/NEXT rewritten to ALT while set */

    /* App opt-out from the latch above. Set it after the zeroing and every
     * VALIDATE click is emitted and alt_latched never toggles: an app whose
     * own gameplay needs two quick clicks (tetris rotating twice) cannot give
     * the second one up to a gesture. Zero keeps the latch, so an app that
     * never touches it is unchanged. App-owned, compiled per app: no topology
     * or ABI version is involved (INPUT-03c). */
    bool     alt_latch_off;

    /* Touch gestures. Set after the zeroing and tap, hold and drag yield no
     * intent while pointer samples are unchanged; the left-edge swipe still
     * yields BACK, the way back an app cannot give up. Zero keeps gestures on,
     * so an app that never touches it gets touch with no source change. */
#ifndef DUNEOS_INPUT_NO_TOUCH
    bool     touch_gestures_off;
#endif

#ifndef DUNEOS_INPUT_NO_TOUCH
    duneos_touch_state_t touch;   /* absent on a board with no touchscreen: dbt defines DUNEOS_INPUT_NO_TOUCH */
#endif
} duneos_input_state_t;

/*
 * Translate one event into 0..max_out intents.
 *
 * Returns the number written. A relative axis can yield several at once (a fast
 * spin), bounded by both max_out and topo->batch_max so a flick cannot flood a
 * redraw loop. `ev` of an unmapped code, or a key release that resolves to
 * nothing, yields 0 — never a spurious INPUT_INTENT_NONE.
 *
 * Takes ev->time_ms as its only clock: long-press resolves from it, with no
 * timer and no task. Velocity-based acceleration is deliberately absent in v1
 * (an 8-item carousel does not want skipping) and can be added later from the
 * same input with no API change.
 */
int duneos_input_translate(const input_topology_t *topo,
                           duneos_input_state_t *st,
                           const input_event_t *ev,
                           duneos_intent_t *out, int max_out);

/* Gives the touch gestures the ABS ranges (INPUT_GET_ABSINFO). duneos_input_open
 * does it; a test or a replay tool calls it itself. Until it is called a touch
 * contact yields pointer samples and no gesture intent. */
void duneos_input_set_abs(duneos_input_state_t *st, const input_absinfo_t *abs);

/* duneos_input_translate() that also reports pointer samples. At most one
 * sample comes out of one event; `ptr` may be NULL when the caller has no use
 * for them. *n_ptr is the number written (0 or 1). Returns the intents. */
#ifndef DUNEOS_INPUT_NO_TOUCH
int duneos_input_translate_ptr(const input_topology_t *topo,
                               duneos_input_state_t *st,
                               const input_event_t *ev,
                               duneos_intent_t *out, int max_out,
                               duneos_pointer_t *ptr, int max_ptr, int *n_ptr);
#else
/* No touchscreen: an inline shim, so a pointer-aware app still builds and the
 * library object carries nothing for it. */
static inline int duneos_input_translate_ptr(const input_topology_t *topo,
                               duneos_input_state_t *st,
                               const input_event_t *ev,
                               duneos_intent_t *out, int max_out,
                               duneos_pointer_t *ptr, int max_ptr, int *n_ptr)
{
    (void)ptr; (void)max_ptr;
    if (n_ptr) *n_ptr = 0;
    return duneos_input_translate(topo, st, ev, out, max_out);
}
#endif

/* True when the board declares a full keyboard — the text-entry entry point
 * uses it to choose the line editor over the on-screen keyboard. */
bool duneos_input_has_keyboard(const input_topology_t *topo);

/*
 * The word a hint line should use for the control that produces `intent` on
 * this board, e.g. "Enter" on a keyboard, "Press" / "Hold" / "Turn" / "Back"
 * on a rotary with buttons. Generic on purpose: the topology carries no button
 * names, only what each one does. Returns a string literal, or NULL when the
 * board cannot produce the intent (MENU on a keyboard, anything on an empty
 * topology) — an app then leaves that hint out rather than name a missing key.
 * TEXT has no label: it is a character, not a control.
 */
const char *duneos_input_intent_label(const input_topology_t *topo,
                                      uint8_t intent);

/*
 * Input preferences (SETTINGS-07, ADR 042 amendment, ADR 054). Two keys of the
 * system prefs file, read by duneos_input_open() and applied to the topology it
 * answers with:
 *
 *   input.encoder_invert  exactly "1" swaps intent_neg/intent_pos of every
 *                         declared axis, relative to the board's own direction
 *                         (encoder.reversed). Anything else leaves it alone.
 *   input.long_ms         decimal milliseconds, INPUT_LONG_MS_MIN..MAX, replaces
 *                         long_ms of every key that already declares intent_long.
 *
 * An absent, empty, unreadable or out-of-range value leaves the board's own
 * topology in force; there is no clamping. The raw delta in duneos_intent_t.value
 * is not negated by the inversion.
 */
#define INPUT_LONG_MS_MIN  300
#define INPUT_LONG_MS_MAX  2000

/* Applies the two preference values (either may be NULL) to `topo` in place.
 * Pure, and not cumulative: the caller starts from the board's topology. */
void duneos_input_apply_prefs(input_topology_t *topo,
                              const char *encoder_invert, const char *long_ms);

/* True when a key declares intent_long with a threshold, the only keys
 * input.long_ms touches. input.encoder_invert has something to flip when
 * topo->n_axes > 0. */
bool duneos_input_has_long_key(const input_topology_t *topo);

/* ----- fd wrapper (libinput_fd.c) ---------------------------------------- */

typedef struct {
    int                  fd;
    input_topology_t     topo;
    duneos_input_state_t st;
#ifndef DUNEOS_INPUT_NO_TOUCH
    input_absinfo_t      abs;    /* valid when topo.flags has INPUT_TOPO_TOUCH */
#endif
} duneos_input_t;

/*
 * Open /dev/input/event0 and query its topology. Returns 0, or -1 with errno
 * set. A kernel without the input driver answers ENOTTY to the query; the
 * topology is then the empty map and translation yields nothing — the SDK must
 * build and behave with both the define and the device absent, so a board that
 * declares no input source is not a special case here.
 *
 * Also reads the two input preferences above (the app's manifest needs FS_READ)
 * and applies them to the topology; a failed read keeps the board's value and
 * does not change the return value.
 */
int duneos_input_open(duneos_input_t *in);

/* The topology as the board declares it, before the preferences: what Settings
 * re-applies a changed preference to. Returns 0, or -1 with `out` left empty. */
int duneos_input_board_topology(const duneos_input_t *in, input_topology_t *out);
void duneos_input_close(duneos_input_t *in);

/* Blocking read of one event, translated. Returns intents written (may be 0),
 * or -1 on a read error. */
int duneos_input_read(duneos_input_t *in, duneos_intent_t *out, int max_out);

/* duneos_input_read() that also returns the pointer samples of a touch frame
 * (at most one per read). *n_ptr is the number written; intents are the return
 * value. -1 on a read error. */
#ifndef DUNEOS_INPUT_NO_TOUCH
int duneos_input_read_ptr(duneos_input_t *in, duneos_intent_t *out, int max_out,
                          duneos_pointer_t *ptr, int max_ptr, int *n_ptr);
#else
static inline int duneos_input_read_ptr(duneos_input_t *in, duneos_intent_t *out, int max_out,
                          duneos_pointer_t *ptr, int max_ptr, int *n_ptr)
{
    (void)ptr; (void)max_ptr;
    if (n_ptr) *n_ptr = 0;
    return n_ptr ? duneos_input_read(in, out, max_out) : -1;
}
#endif

/* The raw fd, for select() alongside other sources. */
int duneos_input_fd(const duneos_input_t *in);

/* select() on `rfds` that waits out `tv` when it fails instead of returning at
 * once: use it where a loop reads "<= 0" as "timeout" (TWDT-01). Returns
 * select()'s result. */
int duneos_input_select(int nfds, fd_set *rfds, struct timeval *tv);
