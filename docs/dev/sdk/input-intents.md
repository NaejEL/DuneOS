# Input and intents

One `.dap` has to be navigable on three very different machines — the
CardPuter's keyboard matrix, the T-Embed's rotary wheel with two buttons, and
later a touchscreen — with **no per-board source edit**. A key code is a
hardware fact; what the user *meant* is not. `libinput` is the SDK layer that
turns whatever events a board emits into a small, closed set of **intents** the
`sdk/ui` widgets dispatch on, so the same binary reads the same way everywhere.

This is the input half of the SDK. For the rest of the SDK surface see
[The SDK](../the-sdk.md); for the hands-on walkthrough see
[Writing an app](../writing-an-app.md). The design is recorded in
[ADR 042](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/042-input-intents-in-the-sdk.md).

## Why intents exist

The launcher once dropped every event that was not `INPUT_EV_KEY`. The
T-Embed's rotary reaches `/dev/input/event0` as `INPUT_EV_REL` / `REL_WHEEL`,
so the board rendered a launcher it could not navigate. Fixing that app-by-app
with `#ifdef`s makes every GUI app board-specific — exactly what a portable
`.dap` must not be.

Raw `KEY_*` codes do not port:

- A keyboard sends `KEY_DOWN`; a wheel sends `REL_WHEEL +1`. Both mean **next
  item**.
- An app that switches on `KEY_*` and never reads `INPUT_EV_REL` appears
  **frozen** on a rotary board — the events arrive, nothing consumes them.
- The fix cannot live in the kernel: synthesising `KEY_DOWN` from `REL_WHEEL`
  inside `drv_input.c` would destroy the raw rotary delta `ui_wave` needs and
  break [ADR 019](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/019-linux-device-interface-semantics.md)'s
  evdev-faithful semantics. `drv_input` stays faithful; translation is the
  app's (via the SDK's) job.

The same principle as display portability: geometry is queried at runtime
through `ioctl(FB_GET_INFO)` rather than compiled in. Input queries
`ioctl(INPUT_GET_TOPOLOGY)` the same way.

## The ten intents

The vocabulary is **closed** — derived from what the `sdk/ui` widgets already
switch on, not invented — and **append-only**, so a `.dap` built before an
intent existed still runs and receives the newcomer as an unknown kind its
widgets ignore. Defined in `<duneos/input_ioctl.h>`:

| Intent | Meaning | Keyboard | Rotary + buttons |
| --- | --- | --- | --- |
| `NONE` | absence of an intent | — | — |
| `PREV` | previous item (primary axis −) | Up | wheel −1 |
| `NEXT` | next item (primary axis +) | Down | wheel +1 |
| `ALT_PREV` | second axis − (e.g. `ui_wave` pan) | Left | latched wheel −1 |
| `ALT_NEXT` | second axis + | Right | latched wheel +1 |
| `VALIDATE` | confirm / select | Enter | knob press |
| `BACK` | cancel / go up | Esc | side key |
| `TEXT` | a character (carried in `ch`) | printable keys | on-screen keyboard |
| `ERASE` | backspace | Backspace | vkbd erase |
| `MENU` | open the app's action menu | *not produced* | knob **hold** (≥ `long_ms`) |

`MENU` is long-press only: it has no legacy key code, so no button may declare
it as its short `intent:` and the keyboard map never yields it — a keyboard
board keeps its letter shortcuts instead.

!!! note "`INPUT_INTENT_BATCH_MAX`"
    A single fast spin can yield several intents from one `read()`. The count is
    clamped (default 8, `INPUT_INTENT_BATCH_MAX`) so a flick cannot flood a
    redraw loop. Size your output array with this constant.

## The two libraries

`libinput` is split into two translation units on purpose
([ADR 042](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/042-input-intents-in-the-sdk.md)):

- **`sdk/input/libinput.c`** — the translation core. Pure: topology + state +
  event in, intents out. No fd, no allocation, no FreeRTOS, no ESP-IDF, so it
  is compiled and tested host-side with `-Wall -Wextra -Werror`.
- **`sdk/input/libinput_fd.c`** — a thin wrapper that opens the device, asks
  for the topology, and runs `read()` through the core.

An app that only needs translation (a test, a replay tool) links the first; a
normal app uses the fd wrapper, declared in `<duneos/input.h>`.

### The fd API

```c
int  duneos_input_open(duneos_input_t *in);              /* open + query topology */
void duneos_input_close(duneos_input_t *in);
int  duneos_input_read(duneos_input_t *in,
                       duneos_intent_t *out, int max_out); /* blocking, translated */
int  duneos_input_fd(const duneos_input_t *in);          /* raw fd, for select()   */
bool duneos_input_has_keyboard(const input_topology_t *topo);
```

`duneos_input_open()` opens `/dev/input/event0`, issues
`ioctl(INPUT_GET_TOPOLOGY)` and caches the answer. A kernel built without the
input driver answers `ENOTTY`; the topology is then the empty map, translation
yields nothing, and **no caller has to special-case the board** — a board that
declares no input source is not an error path.

!!! warning "State must not be file-scope BSS in a captured run"
    `duneos_input_t` (and the bare `duneos_input_state_t`) is **caller-owned**.
    It applies to a **captured** run, which only the QEMU payload makes: there, static BSS lives in the app's heap pool, outside the
    shell slot's bounds, and `api_read`'s pointer validation rejects it. A
    spawned app (every shell command, every service) has its own slot, and its
    static buffers are inside it. Putting the state on the stack or in a struct
    the app already owns works in both modes. Zero it before the first call
    (`duneos_input_open` does the `memset` for you).

### An intent loop

```c
duneos_input_t in;
if (duneos_input_open(&in) != 0) duneos_exit(11);

for (;;) {
    duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
    int n = duneos_input_read(&in, it, INPUT_INTENT_BATCH_MAX);
    if (n <= 0) continue;
    for (int i = 0; i < n; i++) {
        switch (it[i].kind) {
        case INPUT_INTENT_VALIDATE: select_item();      break;
        case INPUT_INTENT_BACK:     goto done;
        case INPUT_INTENT_PREV:     move(-1);           break;
        case INPUT_INTENT_NEXT:     move(+1);           break;
        case INPUT_INTENT_TEXT:     append(it[i].ch);   break;
        default:                    /* unknown kind: ignore */ break;
        }
    }
}
done:
duneos_input_close(&in);
```

In practice apps hand each intent to a widget (`ui_carousel_intent`,
`ui_wave_intent`, …) rather than switching themselves; the launcher and waves
both do this. To wait on input alongside other sources, pass
`duneos_input_fd()` to `select()` — the launcher does so to wake periodically
and refresh its status bar.

Where a loop treats a `select()` return of `<= 0` as a timeout, call
`duneos_input_select(nfds, rfds, tv)` instead (declared in
`<duneos/input.h>`). A `select()` that fails returns at once, so reading it as
a timeout and looping makes the app spin; `duneos_input_select()` waits out `tv`
when the call fails. `poll()` does the same on its own: a failed call waits out its timeout before it returns `-1`. **Never read `select() <= 0` as a timeout.** An app that spun at priority 2 starved the idle task and reset
the board on the task watchdog
([ADR 060](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/060-stop-is-a-request.md)).

## The topology: queried, not compiled in

`ioctl(INPUT_GET_TOPOLOGY)` fills an `input_topology_t` describing what *this*
board's hardware can express, as intents rather than key codes. It is a flat
POD copied out by the kernel from `static const` storage — never allocated, so
a map the ioctl allocates can never be a map it fails to serve on the
CardPuter's 50–80 KiB of free heap.

```c
typedef struct {
    uint16_t version;      /* INPUT_TOPOLOGY_VERSION (1)                 */
    uint16_t flags;        /* INPUT_TOPO_KEYBOARD, …                      */
    uint8_t  n_keys, n_axes, batch_max, reserved;
    input_key_map_t  keys[INPUT_MAP_MAX_KEYS];   /* code → intent / intent_long */
    input_axis_map_t axes[INPUT_MAP_MAX_AXES];   /* REL_* → neg / pos pair      */
} input_topology_t;
```

An all-zero topology (`n_keys == n_axes == 0`, no `INPUT_TOPO_KEYBOARD`) is the
explicit "this board declares no input source" answer, not a failure.

### How bspgen writes the map

The crucial detail: the map is generated into the **kernel's**
`board_config.h`, **not** the app's `<duneos/board.h>`. That is what keeps the
`.dap` board-independent — same binary, same question at runtime, a different
answer per board.

```mermaid
flowchart LR
    Y[board.yaml<br/>buttons + encoder] --> B[duneos-bspgen.py]
    B --> H[kernel board_config.h<br/>DUNEOS_INPUT_*]
    H --> D[drv_input.c]
    D -->|ioctl GET_TOPOLOGY| L[libinput_fd.c]
    L --> C[libinput.c core] --> A[app / sdk-ui widget]
```

A board declares each button with an `intent:` (and optional `intent_long:` +
`long_ms:`); `tools/dbt/input_map.py` derives the injected `KEY_*` code from it
(`INTENT_TO_KEY`), so the board still has exactly one field per button and the
unmigrated raw readers keep seeing the codes they always saw. Replacing
`code: KEY_ENTER` with `intent: VALIDATE` is a breaking schema change —
**both** bspgen and boardgen reject the old `code:` spelling by name.

```yaml
# boards/lilygo-t-embed-cc1101/board.yaml (excerpt)
buttons:
  - pin: 0
    intent: VALIDATE       # knob press → KEY_ENTER
    intent_long: MENU      # knob hold ≥ long_ms
    long_ms: 600
  - pin: 6
    intent: BACK           # side key → KEY_ESC
encoder:
  a_pin: 4
  b_pin: 5
  axis: primary
  counts_per_step: 1       # DETENTS, not raw counts — see below
```

bspgen also records **reachability** as a comment in the generated header
(`Intents NOT reachable on this board: …`): the T-Embed reaches everything but
the second axis, and that gap is reported rather than left silent, so an app
needing an unreachable intent fails visibly on review, not mysteriously on the
board.

!!! warning "`counts_per_step` is in detents, not raw counts"
    The arch HAL already divides raw quadrature counts down to one `REL_WHEEL`
    per mechanical notch. So `counts_per_step: 1` is one item per notch;
    **raising it makes navigation slower**, not faster (2 = one item every two
    notches). Do not raise it "to match a 4-count detent" — that division has
    already happened in the HAL.

## Touch

A board with a touchscreen sets `INPUT_TOPO_TOUCH` in its topology and sends frames on `/dev/input/event0`:
`BTN_TOUCH` (press or release), `ABS_X` and/or `ABS_Y` for what moved, then `SYN_REPORT`. Coordinates are
display pixels; `ioctl(INPUT_GET_ABSINFO)` gives the ranges (`duneos_input_open()` fetches them). Only the
finger that started the contact is followed. The library turns the frames into intents, so an app that reads
intents works on a touch board with no change:

| Gesture | Intent | Hint label |
| --- | --- | --- |
| Tap (under 600 ms, within about 4 % of the screen) | `VALIDATE`, at release | "Tap" |
| Hold (600 ms, no movement) | `MENU` | "Hold" |
| Vertical drag, one per tenth of the short side | finger up `NEXT`, finger down `PREV` | "Swipe" |
| Horizontal drag, one per tenth of the short side | finger left `ALT_NEXT`, finger right `ALT_PREV` | "Swipe" |
| Swipe right from the left edge (6 % of the short side) over 15 % of the short side | `BACK` | "Edge" |

Once a drag leaves the tap area its axis locks for the rest of the contact, and no tap or hold follows. The
thresholds are fractions of the short side of the ABS range, so a finger travels the same distance per item whichever way the screen is held (48 px a step on a 480-pixel short side). The
ALT double-click latch never arms on touch.

An app that needs the position, a grid for instance, reads pointer samples as well:

```c
int duneos_input_read_ptr(duneos_input_t *in, duneos_intent_t *out, int max_out,
                          duneos_pointer_t *ptr, int max_ptr, int *n_ptr);
/* duneos_pointer_t { phase: DOWN | MOVE | UP | CANCEL, x, y, time_ms } */
```

A sample is assembled at the end of a frame, never from a lone axis event. A new contact that starts before
the previous one released gives `CANCEL` for the old one. Set `st.touch_gestures_off = true` after
`duneos_input_open()` and tap, hold and drag stop producing intents while the samples stay the same; the
left-edge swipe still gives `BACK`, so the app keeps a way out. `bin/input` prints the raw events
(`ABS`, `SYN`, `TOUCH` lines) and `bin/intents` prints what the library makes of them (`INTENT <name>` and
`PTR <phase> <x> <y> <ms>`), both until Ctrl-C.

## `has_keyboard()` and the rotary ALT latch

`duneos_input_has_keyboard()` reports the `INPUT_TOPO_KEYBOARD` flag. The
text-entry entry point uses it to choose the line editor (keyboard) over the
on-screen keyboard (everything else). It also disambiguates steering: Up/Down
and the wheel both arrive as `PREV`/`NEXT`, so an app that needs *absolute*
versus *relative* control branches on it.

A board whose only navigation is one wheel reaches the primary pair
(`PREV`/`NEXT`) and nothing else — the second axis a widget like `ui_wave` pans
with is physically unreachable. The answer is a modifier reached by a gesture
the hardware *does* have: a **double-click of `VALIDATE`** toggles an ALT latch
in the translation core (`duneos_input_state_t.alt_latched`), and while it is
set the axis emits the ALT pair instead. It is the rotary analogue of the
CardPuter's Fn/Shift latch. It is armed **only** on a board that declares an
axis (`n_axes > 0`), so a keyboard board — which already reaches ALT through
its arrows — never latches, and its `VALIDATE` is only ever `VALIDATE`.

An app with no second axis (`files`, `drview`, `radar`) keeps its wheel on its
primary function even while latched; it tells the two cases apart with
`duneos_input_has_keyboard()`, because without a keyboard the latched wheel is
the only source of the ALT pair.

## Input preferences

`duneos_input_open()` reads two keys of the system prefs file
([ADR 054](../../adr/054-persisted-system-preferences.md)) and applies them to the
topology the board answered with, in `duneos_input_apply_prefs()` (pure, in
`libinput.c`, host-tested by `test_input_prefs`):

| key | value | effect |
| --- | --- | --- |
| `input.encoder_invert` | exactly `1` | swaps `intent_neg`/`intent_pos` of every declared axis |
| `input.long_ms` | decimal ms, 300-2000 | replaces `long_ms` of every key that already declares `intent_long` |

**Invert is relative to the board.** It flips whatever direction the topology
carries, `encoder.reversed` included: on a board that reverses, `1` gives back
the unreversed direction. A board that later sets `reversed: true` therefore flips
the meaning of a saved choice. The raw `duneos_intent_t.value` is not negated, and
keyboards and buttons are untouched. **The hold time never gives a long intent to
a key that has none**; it only moves the threshold of keys that do.

**Fallback rule.** An absent key, an empty value, `-ENODEV` (no `/data`),
`-EACCES`, `-ENOMEM` or any malformed or out-of-range value (no clamping) leaves
the board's topology in force, and `duneos_input_open()` still returns 0. The reads
are skipped when the topology has nothing for them to change (no axis, no
long-capable key), so the CardPuter pays nothing.

**FS_READ.** The read goes through `duneos_pref_get`, so every app that lists
`$SDK/input/libinput_fd.c` must declare FS_READ (bit 32), or it gets `EACCES` and a
`klog` deny line at each start.
`tools/dbt/tests/test_input_pref_readers_need_fs_read.py` enforces it.

An app already running keeps the topology it opened with; the new value reaches an
app at its next start. Settings re-applies it to its own session, from
`duneos_input_board_topology()` (the topology before the prefs), so the change is
felt where it was made. Raw readers (`bin/input`, `g_shell`) do not see the prefs.

## Hints: name controls, never keys

`duneos_input_intent_label()` returns the word a hint line should use for the
control that produces a given intent on *this* board — "Enter"/"Esc" on a
keyboard, "Press"/"Hold"/"Turn"/"Back" on a rotary with buttons. It returns
`NULL` when the board cannot produce the intent, so an app leaves that hint out
rather than naming a missing key. Never hard-code a key name in a hint.

## Apps that stay keyboard-only

Portability is opt-in: an app becomes portable by reading intents, and nothing
else makes it so. Two apps deliberately still read `/dev/input/event0` and
switch on `KEY_*` directly (enumerated once, authoritatively, at the top of
`sdk/input/include/duneos/input.h`):

- **`bin/input`** — a raw diagnostic by design: it prints events, not intents,
  and already works on a rotary board. No marker.
- **`g_shell`** — free-text command entry with Tab completion and history,
  keyboard-only by design.

### The `requires: {keyboard}` marker

A keyboard-only app declares the fact in its manifest:

```yaml
# apps/user/g_shell/duneos.yaml
requires:
  keyboard: true
```

The launcher reads this and marks the app as unavailable on a board without a
keyboard, rather than letting the user launch something that will appear
frozen. `files`, `drview`, `radar`, `i2cscope`, `wifi`, `launcher`, `waves`,
`snake` and `tetris` have all been migrated to intents and carry no such
marker.

## Games: `sdk/game/game_intents`

2-D continuous control (snake, tetris) was originally ruled "not expressible as
intents". That ruling was reversed: the games now read intents through
`sdk/game`, with what each intent *means* to each game isolated as pure,
host-tested decisions in `sdk/game/game_intents.c`
(`tetris_action()`, `snake_action()`, `game_pause_choice()`, …).

Each takes the `bool keyboard` from `duneos_input_has_keyboard()`, because the
same intent means different things on absolute (keyboard) versus relative
(wheel) steering — e.g. tetris `PREV` rotates on a keyboard but moves left on a
wheel, and `MENU` (wheel-only) is a hard drop. The full mapping is the table in
[ADR 042's amendment on games](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/042-input-intents-in-the-sdk.md).

Because the games need two quick `VALIDATE` clicks for their own gameplay
(tetris rotating twice), `game_open()` sets `duneos_input_state_t.alt_latch_off`
— an app-owned opt-out that emits every `VALIDATE` click and never toggles the
latch. Leaving it zero (the default `memset` leaves) keeps the latch, so no
other app changes. Snake's relative turns queue up to two, one applied per
tick, so two fast notches are a U-turn over two steps.
