# ADR 042 — Input intents translate in the SDK, from a board topology the kernel serves

**Status:** Accepted · 2026-11-11

## Context

`apps/user/launcher/launcher.c` dropped every event that was not `INPUT_EV_KEY`. The
T-Embed's rotary reaches `/dev/input/event0` as `INPUT_EV_REL` / `REL_WHEEL`, and
nothing in `apps/` or `sdk/` consumed it, so the board rendered a launcher it
could not navigate. One `.dap` has to be navigable on a keyboard matrix, on a
rotary with two buttons, and later on a touchscreen, with no per-board source
edit — which display portability already achieves by querying geometry through
`ioctl(FB_GET_INFO)` at runtime.

## Decision

**Apps dispatch on ten intents, not on key codes.** `NONE, PREV, NEXT,
ALT_PREV, ALT_NEXT, VALIDATE, BACK, TEXT, ERASE`, and `MENU` appended by the
INPUT-02 amendment below — derived from what the
`sdk/ui` widgets already switch on, not invented. 2-D continuous control
(`snake`, `tetris`, `sdk/game`) is not expressible here and keeps raw codes.

**Translation lives in an SDK library** (`sdk/input/libinput.c`), **driven by a
runtime query** (`ioctl(INPUT_GET_TOPOLOGY)`) whose map is generated into the
kernel's `board_config.h` — not into the app's `_board.h`, so the `.dap` stays
board-independent. The three rejected alternatives:

- **A translator daemon.** `drv_input.c` has one device node and no fan-out, so a
  daemon reading the ring steals events from the foreground app, and
  re-injecting through `INPUT_INJECT_EVENT` feeds the same ring.
- **A kernel translator.** Synthesising `KEY_UP` from `REL_WHEEL` inside
  `drv_input.c` would silently fix the nine apps that then read raw codes, but it
  destroys the rotary delta `ui_wave` needs and contradicts
  [ADR 019](019-linux-device-interface-semantics.md)'s evdev-faithful semantics.
- **Compile-time mapping per board.** That is the thing this replaces: it makes
  every GUI app board-specific, which is what `_board.h` is for and what a
  `.dap` must not be.

The kernel's only change is the query. The map is `static const`, never
allocated: the CardPuter runs 50-80 KiB free heap and a map the ioctl allocates
is a map the ioctl can fail to serve.

**A button declares `intent:`, and its key code is derived from it.** Replacing
`code: KEY_ENTER` with `intent: VALIDATE` is a breaking board-schema change, so
bspgen and boardgen both reject the old spelling by name rather than generating
an empty map. The derived code keeps the six unmigrated raw readers behaving
exactly as before on the T-Embed.

**Long-press is in v1** so that *vocabulary reachability* is a board-declaration
property now rather than an API change later. `reachable_intents()` computes what
a board's topology can express, and a gap is written into the generated header
("Intents NOT reachable on this board: …") and asserted by a test. The T-Embed
reaches everything but the second axis; that is reported, not silently
incomplete.

**Each pure core is a TU of its own, and each app lists what it links.** The
translation core and the on-screen keyboard state machine carry no fd, no
allocation, no FreeRTOS and no ESP-IDF, and are compiled host-side with
`-Wall -Wextra -Werror`; their rendering and fd halves are separate files. The
text-entry entry point reaches the keyboard only through a backend pointer the
app passes — no weak symbol, no registry — so an app that does not list
`ui_vkbd.c` links zero bytes of it. App code shares a 64 KiB exec pool, and a
board with a physical keyboard must not pay for one it cannot use. The mechanism
is documented in `<duneos/ui_vkbd.h>` and nowhere else.

`sdk/input/libinput.c` is deliberately **not** resolved by a `capabilities:`
token: `input` already means the producer side (the pin defines the scanning
daemons need), and per-app `sources:` is what makes the claim above verifiable
by symbol-table inspection rather than by argument.

## Consequences

**Accepted and documented:** six apps still read `/dev/input/event0` and switch
on `KEY_*` — bin/input, drview, files, g_shell, i2cscope, radar. Nine did before
this cycle; launcher, waves and wifi were migrated. They are unchanged and
keyboard-only — on a rotary board they appear frozen. Enumerated once, at the top
of `sdk/input/include/duneos/input.h`, and contradicted nowhere. (The spec's
out-of-scope line says eight and its context section says ten; both counted the
two producer-side opens. Six is the consumer count.) An app becomes portable by reading intents; no kernel
change will do it for them.

**A conflict, settled: the widget mapping moves, not the topology.** The first
implementation inverted waves on the CardPuter — `ui_wave_intent` sent the
primary pair (PREV/NEXT) to pan, so with `KEY_UP`→PREV the up arrow panned
where it used to zoom, against the CardPuter's long-standing LEFT/RIGHT = pan,
UP/DOWN = zoom. The Product Owner's ruling was to keep the CardPuter exactly, so
`ui_wave_intent` now sends **PREV/NEXT to zoom and ALT_PREV/ALT_NEXT to pan**:
the topology binds UP/DOWN to the primary pair and LEFT/RIGHT to ALT, so this
restores the keyboard behaviour without touching the shared map. Waves is the
one widget whose primary axis is not its selection — it is the zoom, by the
keyboard it was designed on.

**The rotary consequence, and the modifier that answers it.** On a board whose
only navigation is one wheel, the primary pair is all it reaches, so waves could
zoom but never pan. A double-click of VALIDATE toggles an ALT latch in
`libinput`'s translation core (`duneos_input_state_t.alt_latched`), and while it
is set the axis emits the ALT pair — the wheel pans. It is the rotary analogue
of the CardPuter's Fn/Shift latch: a modifier reached by a gesture the hardware
has. Armed only on a board that declares an axis (`topo->n_axes > 0`), so a
keyboard board, which already reaches ALT through its arrows, never latches and
its VALIDATE is only ever VALIDATE. The T-Embed's wheel therefore zooms at rest
and pans while latched; the Product Owner chose that default over its inverse to
keep the mechanism board-agnostic (no per-topology default-latch state).

`DUNEOS_ABI_VERSION` is unchanged: the new surface is an ioctl, and no kernel
export-table entry was added.

## Amendment — 2026-12-08, INPUT-02: `MENU`, the tenth intent

**Context.** wifi's rescan, disconnect and forget fired only on the `TEXT`
letters `r`/`d`/`f`, which only a keyboard emits, so on the T-Embed they were
unreachable. No intent of the original set meant "open a menu", and a long-press must
name an existing one. The Product Owner chose a new generic intent over a fixed
"Actions…" row or overloading VALIDATE (`specs/SPEC-input-02-wifi-intents.md`,
Q1).

**`INPUT_INTENT_MENU` is appended after `ERASE`**; no existing value moves.

- **Long-press only.** It has no legacy key code, and a button's injected code is
  derived from its short `intent:`, so `intent: MENU` is rejected by name and
  only `intent_long: MENU` is valid. Inventing a key code for it would hand the
  six raw readers a code they do not know (Q7).
- **Unreached by the keyboard.** `keyboard_intent()` never yields it, so a
  keyboard topology is credited with every intent except MENU, and the
  CardPuter's generated header says so. The CardPuter keeps its letter
  shortcuts and has no menu (Q2).
- **The T-Embed declares it**: knob press = VALIDATE, knob hold
  (`long_ms: 600`) = MENU — the first board to declare `intent_long:` at all.

**No `INPUT_TOPOLOGY_VERSION` bump** (it stays 1), and no `DUNEOS_ABI_VERSION`
bump. `input_topology_t`'s layout is unchanged (intents are `uint8_t`), and a
bump would make `libinput_fd.c` hand every `.dap` built before this cycle an
empty topology — a frozen T-Embed. An old `.dap` instead receives kind 9 and
every widget's `default:` ignores it.

**VALIDATE on a long-capable key is release-timed.** A key with `intent_long`
resolves on release (`btn_gpio` injects no REPEAT, so MENU too resolves at
release, never at the threshold — a roadmap follow-up). On the T-Embed that
applies to every app: launcher, waves, the vkbd and wifi validate on release, a
hold of `long_ms` or more yields MENU, and an app that does not handle MENU
ignores it, so a slow press no longer launches.

**The double-click rule on a long-capable key.** The held-key path used to
return before the ALT-latch logic, so declaring `intent_long` on the knob would
have silently killed waves' pan. A short click resolved on release now takes
part in the double-click exactly like a click resolved on press, its gap
measured **press to press**. A long press is not a click: it neither completes
a double-click nor anchors one, so hold-then-click never flips the latch.

**Two helpers, both pure and host-tested.** `duneos_input_intent_label()` in
`libinput.c` gives the generic word for the control producing an intent
("Enter", "Esc" on a keyboard; "Turn", "Press", "Hold", "Back" on the T-Embed),
so hints name only controls the board has. `sdk/ui/ui_action_menu.c` is an
intent-driven list of verbs with caller-owned state and no allocation, linked
only by the app that lists it. wifi is now fully migrated: every action it has
is reachable by intents alone, and its keyboard path is unchanged.

## Amendment — 2026-12-11, INPUT-03: the remaining raw readers, app by app

The "six raw readers" of the Consequences section above are no longer six. This
amendment states the current list; `sdk/input/include/duneos/input.h` carries
it, with a reason per app, and nothing else enumerates it.

**Ruling, per app** (`specs/SPEC-input-03a-browsing-apps-intents.md`):

| app | ruling | cycle |
| --- | --- | --- |
| files, drview, radar | migrated to intents; every widget they use already had an intent entry point | INPUT-03a |
| bin/input | raw by design: a diagnostic that prints events, not intents. It already works on the T-Embed (prints the wheel's `INPUT_EV_REL`, the side key's `KEY_ESC` ends it), so no marker (Q4) | — |
| g_shell | raw by design: free-text entry with Tab completion and history is not a wheel interaction. Declares `requires: {keyboard: true}` (REQ-02), so the launcher marks it on a board without a keyboard (Q5) | INPUT-03a |
| i2cscope | to migrate: two screens take free hex text (vkbd through `ui_text_entry`), and `r` rescan needs a MENU action | INPUT-03b |
| snake, tetris (`sdk/game`) | to migrate | INPUT-03c |

**PO override of the 2-D decision.** The Decision section's "2-D continuous
control is not expressible as intents, and is not meant to be" is reversed by
the PO: snake and tetris are scheduled to read intents as INPUT-03c. That cycle
must first settle four conflicts with today's `libinput.c` — a double-click
never reaches an app on a board with an axis (the latch swallows it), MENU is
release-timed, the keyboard arrows and the wheel arrive as the same intents, and
the games gain features (pause, hard drop) they do not have. Until it lands,
they keep raw codes and their `requires: {keyboard: true}` marker.

**files' BACK without a keyboard (Q2).** On a board whose topology has no
keyboard, BACK in the browser goes to the parent directory, and quits from `/`.
On a keyboard Esc still quits from anywhere and Left goes up. No ".." row, no
action menu.

**radar's demo toggle (Q3).** VALIDATE toggles demo mode on every board. On the
CardPuter that adds Enter alongside `d` — Enter did nothing in radar before, so
the change is additive and needs no topology branch or action menu.

**The ALT latch in an app with one axis (Q7).** files, drview and radar have no
second axis. While the double-click latch is set the wheel keeps its primary
function: it never means parent, enter or back. On a keyboard the ALT pair is
Left/Right and keeps its old meaning (files: parent/enter, drview's viewer:
back, radar: nothing). An app tells the two apart with
`duneos_input_has_keyboard()`, because without a keyboard the latched wheel is
the only source of the ALT pair.

No change under `sdk/input/`, `sdk/ui/`, the kernel or the boards;
`DUNEOS_ABI_VERSION` and `INPUT_TOPOLOGY_VERSION` are unchanged.

## Amendment — 2026-12-11, INPUT-03c: snake and tetris read intents through `sdk/game`

The Decision's sentence "2-D continuous control (`snake`, `tetris`,
`sdk/game`) is not expressible here and keeps raw codes" is **superseded** for
snake and tetris (`specs/SPEC-input-03c-games-wheel.md`). `sdk/game` reads
`<duneos/input.h>` instead of `/dev/input/event0`; its tick-or-input wait
returns one intent per call and delivers the rest of a multi-intent batch on the next
calls, before any new read, so N notches are N actions. Their
`requires: {keyboard: true}` marker is dropped. What an intent means to each
game is pure code in `sdk/game/game_intents.c`, host-tested by
`tests/host/test_game_intents`.

"Keyboard board" means `duneos_input_has_keyboard(topo)`; "wheel board" means
it is false.

| | Keyboard board (CardPuter) | Wheel board (T-Embed) |
| --- | --- | --- |
| **tetris** PREV | rotate (Up) | move left |
| **tetris** NEXT | soft drop (Down, repeats while held) | move right |
| **tetris** ALT_PREV / ALT_NEXT | move left / right | move left / right |
| **tetris** VALIDATE | rotate (Enter, additive) | rotate |
| **tetris** MENU | not produced | hard drop: falls to its rest row and locks at once |
| **tetris** BACK | quit (Esc) | pause |
| **snake** PREV/NEXT/ALT_PREV/ALT_NEXT | absolute Up/Down/Left/Right | relative: NEXT/ALT_NEXT turn right (clockwise), PREV/ALT_PREV turn left |
| **snake** VALIDATE | toggle pause (Enter, additive) | toggle pause |
| **snake** MENU | not produced | toggle pause |
| **snake** BACK | quit (Esc) | pause |

In pause (both games, every board) the world stops and the wheel is ignored;
VALIDATE (or MENU) resumes, BACK quits. On the game-over screen the keyboard
keeps "any key" restarts and Esc quits; a wheel board restarts on VALIDATE or
MENU, quits on BACK and ignores the wheel. Every hint names its controls
through `duneos_input_intent_label()`. Snake's relative turns queue up to two,
each relative to the last queued heading, one applied per tick, extra turns
dropped: two fast notches are a U-turn over two steps. The keyboard keeps the
old `set_dir` rule (last key wins, reversal against the current heading
refused).

**The four conflicts the INPUT-03 amendment recorded, resolved:**

1. **Double-click latch.** `duneos_input_state_t` gains `alt_latch_off`, an
   app-set opt-out. Zero — what `duneos_input_open`'s memset leaves — keeps
   the latch, so no other app changes; set, every VALIDATE click is emitted and
   `alt_latched` never toggles. `game_open()` sets it, so two quick clicks
   rotate twice. The ALT pair is still handled like the primary pair on a wheel
   board, as a safety net.
2. **MENU is release-timed.** Accepted: tetris' hard drop fires when the knob
   is let go after ≥600 ms. A shorter press rotates; a longer one hard-drops
   and does not rotate. Threshold firing stays the open `btn_gpio` follow-up.
3. **Keyboard arrows and the wheel arrive as the same intents.** The games
   branch on `duneos_input_has_keyboard()`. A board with both a keyboard and a
   wheel takes the keyboard branch, so its wheel steers snake absolutely
   up/down — accepted.
4. **New features.** Pause is BACK on a wheel board (BACK again quits,
   VALIDATE resumes) and VALIDATE/MENU in snake; tetris' hard drop is MENU.
   The keyboard gains only Enter (tetris rotate, snake pause), which was
   unbound in both.

`INPUT_TOPOLOGY_VERSION` and `DUNEOS_ABI_VERSION` are unchanged: the state
struct is app-owned and compiled into each app; the kernel never sees it.

## Amendment — 2026-12-11, INPUT-03b: i2cscope reads intents

i2cscope is migrated (`specs/SPEC-input-03b-i2cscope-wheel.md`). Every screen —
the main menu, the no-I2C screen, scan, xfer, sniff and scenario — reads
`<duneos/input.h>`; the screen interface carries a `duneos_intent_t`, and
sniff's mid-capture stop check reads the libinput fd and looks for BACK. The
wheel moves the lists, the action menu and the on-screen keyboard; a press is
Enter, the side key is Esc. A latched wheel keeps moving the lists by one row.

**Hex text.** Scan's `reg: ` and xfer's `tx: ` prompts go through
`ui_text_entry` with `ui_vkbd_backend()`: the line editor on a keyboard, the
vkbd below the entry line on a board without one, the result area shrinking
above it (xfer then shows its newest log entries). The existing vkbd layout
holds every character the two parsers accept (`0-9`, `a-f`, space, `r`); no
hex-only layout.

**Letter commands → MENU.** A keyboard keeps its letters (taken as
`INPUT_INTENT_TEXT`); a board without one reaches the same action through
`INPUT_INTENT_MENU` and `<duneos/ui_action_menu.h>`:

| screen | keyboard letter | MENU entry |
| --- | --- | --- |
| scan list (also empty) | `r`/`R` | Rescan |
| sniff (not capturing) | `s`/`S` | Save VCD ("nothing to save" without a capture) |
| scenario list (also empty) | `r`/`R` | Rescan |
| scenario result | `r`/`R` | Run again |

MENU on a screen with no letter command (main menu, xfer, the read prompt,
sniff mid-capture) is ignored: no empty or one-item menu. After a submit in
scan or xfer the entry is cleared and stays open for the next command on both
boards, the vkbd's own length included; BACK leaves it. The no-I2C screen
quits on any intent, wheel turn included. Hints name controls through
`duneos_input_intent_label()`, letters only when the board has a keyboard.

**Keyboard differences.** On a keyboard the app drops PREV/NEXT in the two
prompts, so Up/Down stay inert there as before, and drops the ALT pair on its
lists, so Left/Right stay inert as before. One difference remains: Fn+Backspace
(`KEY_DELETE`) forward-delete is lost in the prompts, because the keyboard map
in `libinput.c` yields no intent for it — already true of wifi's prompt, and
fixing it is an SDK change. The sniff status line abbreviates "edges" to "edg"
so "Enter" and "Esc" fit 29 columns.

No change under `sdk/`, the kernel or the boards; `INPUT_TOPOLOGY_VERSION` and
`DUNEOS_ABI_VERSION` are unchanged.

## Amendment — 2026-12-15, SETTINGS-07: two preferences adjust the topology

`duneos_input_open()` reads `input.encoder_invert` and `input.long_ms` from the system
prefs ([ADR 054](054-persisted-system-preferences.md)) and applies them to the topology
the kernel answered with (`duneos_input_apply_prefs()`, pure, in `libinput.c`). The
topology struct, `INPUT_TOPOLOGY_VERSION`, the kernel and `DUNEOS_ABI_VERSION` are
unchanged.

- **Invert is relative to `reversed`.** `1` swaps `intent_neg`/`intent_pos` of every
  axis in a topology that already carries the board's `encoder.reversed`. libinput cannot
  know the physical rotation, only the topology, so the preference flips the board's
  chosen default; a board that later sets `reversed: true` flips what a saved `1` means.
  `duneos_intent_t.value` stays the raw delta, as it is on a reversed board today.
- **The long-press override only reaches keys that already have one.** `input.long_ms`
  (300-2000 ms, no clamping) replaces `long_ms` where `intent_long != NONE && long_ms > 0`.
  It never gives a long intent to a key without one, and the double-click latch rule is
  unchanged under the new threshold.
- **Fallback.** An absent or empty value, a failed read, or a malformed or out-of-range
  value leaves the board topology in force, and `duneos_input_open()` still returns 0. A
  read is skipped when the topology has nothing for it to change, which spares the
  CardPuter two file reads per app start.
- **FS_READ is a requirement of every libinput consumer.** The read is `duneos_pref_get`,
  gated at call time (ADR 047). Every app listing `libinput_fd.c` declares FS_READ;
  `tvbgone` was the only one without it, and `test_input_pref_readers_need_fs_read.py`
  keeps it that way.

Settings (Input panel) is the editor. It re-applies a saved value to its own session
from `duneos_input_board_topology()`; other apps pick it up at their next start, the
theme's rule.

## Amendment — 2026-12-18, PORT-P4-04: touch is a topology the intents cover

A board with `INPUT_TOPO_TOUCH` emits `BTN_TOUCH`, `ABS_X`, `ABS_Y` and `SYN_REPORT` frames, and the translation core in `sdk/input` turns them into the existing intents: tap `VALIDATE`, hold `MENU`, vertical drag `PREV`/`NEXT`, horizontal drag `ALT_PREV`/`ALT_NEXT`, left-edge swipe `BACK`. The vocabulary is unchanged, translation stays in the SDK, `INPUT_TOPOLOGY_VERSION` stays 1 (the ABS ranges come from the appended `INPUT_GET_ABSINFO`), and an intent still carries no position: a front that needs one reads pointer samples. See [073](073-touch-input.md).
