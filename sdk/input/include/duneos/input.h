#pragma once

/*
 * DuneOS SDK — libinput: events to intents.
 *
 * One .dap navigates a CardPuter (keyboard matrix), a T-Embed (rotary + two
 * buttons) and a touch screen, with no per-board source edit. The
 * board says what its hardware can express through ioctl(INPUT_GET_TOPOLOGY);
 * this library turns the events it emits into the ten intents the sdk/ui
 * widgets dispatch on. Same shape as display portability: the geometry is
 * queried at runtime, never compiled in.
 *
 * ---------------------------------------------------------------------------
 * LIMITATION — this layer is opt-in. These still read /dev/input/event0 and
 * switch on KEY_* codes directly, each for a stated reason (INPUT-03, ADR 042):
 *
 *   bin/evtest     raw diagnostic, by design: it prints events, not intents.
 *                  It already works on a rotary board (it prints the wheel's
 *                  INPUT_EV_REL) and, as Linux's evtest, ends on an interrupt
 *                  (Ctrl-C), not on a key. No marker.
 *   g_shell        free-text command entry with Tab completion and history,
 *                  keyboard-only by design. Its manifest declares
 *                  requires: {keyboard: true} (REQ-02), so the launcher marks
 *                  it on a board without a keyboard.
 *
 * kb_iomatrix also opens the device, but only to inject — it is a producer, not
 * a reader. The GPIO buttons and the encoder push into the ring from the kernel.
 *
 * Migrated: launcher, waves, wifi (INPUT-02), files, drview, radar (INPUT-03a),
 * i2cscope (INPUT-03b: hex prompts through ui_text_entry and the vkbd), snake
 * and tetris through sdk/game (INPUT-03c, which reversed the "2-D control
 * is not expressible as intents" ruling and set alt_latch_off), plus settings,
 * subghz and test_requires_psram, which were written on intents. wifi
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
 * Touch, on a board that has it (DUNEOS_HAVE_TOUCH in <duneos/board.h>; compiled out elsewhere):
 *
 *   tap                            VALIDATE
 *   finger up / down               NEXT / PREV, one at once and one more every 32 px
 *   finger left / right            ALT_PREV / ALT_NEXT, the same way
 *   right from the left edge       BACK, when the finger leaves
 *   held still, then released      MENU
 *
 * Every widget with one axis takes both pairs, so any swipe moves it. For the position itself, read
 * `st.touch` after each duneos_input_read(), or the ABS_X / ABS_Y events from the fd.
 */
#if !defined(DUNEOS_HAVE_TOUCH) && defined(__has_include)
#  if __has_include(<_board.h>)
#    include <_board.h>
#  endif
#endif

#ifdef DUNEOS_HAVE_TOUCH
#define INPUT_TOUCH_SLOP_PX  12    /* a finger that moved less has not moved */
#define INPUT_TOUCH_STEP_PX  32
#define INPUT_TOUCH_EDGE_PX  20
#define INPUT_TOUCH_BACK_PX  48
#define INPUT_TOUCH_LONG_MS  600

enum { INPUT_TOUCH_STILL = 0, INPUT_TOUCH_HORIZONTAL, INPUT_TOUCH_VERTICAL, INPUT_TOUCH_BACK };

typedef struct {
    bool     down;
    uint8_t  has;            /* bit 0: x is known, bit 1: y                          */
    uint8_t  move;           /* INPUT_TOUCH_*, decided once per touch                */
    int16_t  x, y;           /* screen pixels; the last position stays after a release */
    int16_t  x0, y0;         /* where the finger landed                              */
    int16_t  anchor;         /* position of the last step along the axis             */
    uint32_t since_ms;
} duneos_touch_t;
#endif

/*
 * Translation state. CALLER-OWNED and never file-scope BSS in a captured app:
 * static BSS lives in the app's heap pool, outside the shell slot's bounds, and
 * api_read's pointer validation rejects it (CLAUDE.md). Put it on the stack or
 * in a struct the app already owns, and zero it before the first call.
 */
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

#ifdef DUNEOS_HAVE_TOUCH
    duneos_touch_t touch;
    /* App opt-out from the horizontal steps, for one that follows `touch` itself. Taps, BACK and
     * MENU still come. */
    bool     touch_follow;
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

/* The raw fd, for select() alongside other sources. */
int duneos_input_fd(const duneos_input_t *in);

/* select() on `rfds` that waits out `tv` when it fails instead of returning at
 * once: use it where a loop reads "<= 0" as "timeout" (TWDT-01). Returns
 * select()'s result. */
int duneos_input_select(int nfds, fd_set *rfds, struct timeval *tv);
