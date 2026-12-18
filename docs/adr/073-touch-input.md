# ADR 073 — Touch input: absolute-pointer events, gesture intents and pointer samples

**Status:** Proposed · 2026-12-18 — accepted once the Guition JC4880P443C headless touch board run passes (`specs/SPEC-port-p4-04-touch.md`, AC17 H1 to H5, and H6 on the CardPuter and the T-Embed).

## Context

The Guition JC4880P443C has a 480x800 capacitive panel behind a Goodix GT911 on I2C bus 0 (0x5D, shared with the ES8311, the camera SCCB, CN3 and JP1). No input source of DuneOS was a pointer: `INPUT_EV_ABS`, `ABS_X`, `ABS_Y` and `ABS_PRESSURE` were reserved in `input_ioctl.h` with no producer and no reader, [ADR 042](042-input-intents-in-the-sdk.md) named a touchscreen only as a future input, and [ADR 068](068-launcher-core-and-fronts.md) left the touch path undecided, warning that translating a pointer into intents alone would lose the position a grid needs.

The board's sources disagree on the GT911 reset and interrupt lines: RST 22 / INT 21 (the schematic mirror and the xiaozhi configuration), RST 3 and no INT (the one source marked "verified on hardware"), and both unconnected (the Arduino BSP examples). The LCD&CSI schematic sheet is not in the mirror.

## Decision

**1. The producer is a kernel driver on the INT line, polling when the board has none.**

| | Kernel driver on INT (chosen) | Userspace daemon (`/dev/i2c-0` + `INPUT_INJECT_EVENT`) |
| --- | --- | --- |
| RAM | one kernel task: stack 3072 B like `screen_power.c`, plus TCB and about 100 B static, all internal | app slot 560 B + 4096 B default stack + TCB + manifest bookkeeping; code in PSRAM (P4 data pool) |
| Idle bus traffic | none: the controller raises INT only while touched | polls at 10-16 ms touched or not, 60-100 transactions/s on a bus shared with the audio codec |
| Latency, finger to event | INT edge + one read (2-byte register address + 1 + 8 bytes, about 1.2 ms at 100 kHz) + push, about 2 ms | half to one poll period on average (5-16 ms) + the same read + an inject ioctl + a task switch |
| Wake source / sleep | the INT line can join [ADR 069](069-event-driven-input-and-light-sleep.md)'s sleep-ready state later | a polling task forbids light sleep |
| Without an INT pin | the same task, polling at `poll_ms` | the same as above |

The daemon's only advantage is "no kernel code". The encoder already lives in the kernel and INPUT-ISR-01 moves the buttons there. The ISR only signals a semaphore; every I2C read is in the task, through the same mutex-protected `i2c_transfer()` as the gpio expanders. The driver writes one register, the buffer status 0x814E, and never the configuration area 0x8047-0x80FF. Consecutive bus errors back off (50 ms doubling to 1 s) with one warning and never spin.

**2. Events are Linux's.** A touch frame is, in this order and only the parts that changed:
`INPUT_EV_KEY`/`BTN_TOUCH` (0x14a, press or release), `INPUT_EV_ABS`/`ABS_X`, `ABS_Y`, then `INPUT_EV_SYN`/`SYN_REPORT` (0/0). `BTN_TOUCH` collides with no DuneOS key code (all below 0x100). The frame delimiter lifts [ADR 019](019-linux-device-interface-semantics.md) deviation E3 for the touch producer only: keys, buttons and the encoder still emit no `SYN_REPORT`. A move along one axis sends only that axis, which a fixed order with ABS_Y last could not express. With several fingers only the track that started the contact is reported, and if it lifts the contact ends. Multi-touch (`ABS_MT_*`) and pressure are out of scope.

**3. Coordinate space.** The board's `touch: swap_xy / mirror_x / mirror_y` map controller coordinates to the **panel-native frame** (480x800 portrait on the Guition), never to a guessed framebuffer orientation. The driver then applies the display rotation as a separate second step, `gt911_panel_to_display()`: the inverse mapping `fbx_point_to_logical()` of `lib/fb_xform` (ADR 075), fed `DUNEOS_DISPLAY_ROTATION`, so `display.rotation` stays the one rotation fact. Rotation 0, the Guition held portrait with the camera on top, is the identity; another value (or a future runtime orientation setting) turns the events and the `INPUT_GET_ABSINFO` size into the turned `/dev/fb0` frame. Events and `INPUT_GET_ABSINFO` are in the space that step returns, so an app hit-tests against `FB_GET_INFO` geometry with no board knowledge. `touch.x_max/y_max` default to the panel-native 480x800 on the Guition; absent, the range is read from the controller.

**4. Topology without a version bump.** `INPUT_TOPO_TOUCH` is a new bit in the existing `flags`. The ranges come from a new appended ioctl `INPUT_GET_ABSINFO` (0x05, `input_absinfo_t {x_min, x_max, y_min, y_max}`), because `input_topology_t` is copied whole into the app's buffer and growing it would overflow every older `.dap`. `INPUT_TOPOLOGY_VERSION` stays 1 (a bump would turn every existing `.dap`'s topology into the empty map). `INPUT_GET_ABSINFO` answers `-1`/`ENOTTY` without touch and `ENODEV` when the controller did not answer at boot; `duneos_input_open()` then drops the flag from its copy. `DUNEOS_ABI_VERSION` is unchanged.

**5. The SDK turns frames into two things** (`sdk/input/libinput.c`, still pure):

- **Gesture intents**, so every intent-only app works on a touch-only board with no source change. The thresholds are fractions of the ABS ranges, quoted for 480x800:

| Gesture | Rule | Intent |
| --- | --- | --- |
| Tap | down then up within slop (`min(w,h)/25`, 19 px) and under 600 ms | `VALIDATE` at release |
| Hold | within slop, the first frame at or after down + 600 ms, or the release if no frame came earlier; no `VALIDATE` follows | `MENU` |
| Axis lock | once travel exceeds slop, the dominant component locks for the contact; no tap or hold follows | |
| Vertical drag | one per `short/10` (48 px on 480x800), while dragging | finger up `NEXT`, down `PREV` |
| Horizontal drag | one per `short/10` (48 px) | finger left `ALT_NEXT`, right `ALT_PREV` |
| Left-edge swipe | starts at x < `6 %` of the short side (29 px), locks horizontal, travels `15 %` of the short side (72 px) rightwards | one `BACK`, no ALT intent |

  A batch never exceeds `batch_max`; the surplus is dropped, not carried over. The ALT double-click latch never arms on touch. `duneos_input_intent_label()` answers "Tap", "Hold", "Edge" and "Swipe". Every vertical step is also a valid reading of Up/Down on a one-axis widget, as the keyboard's arrows already are.
- **Pointer samples** (`duneos_pointer_t`: DOWN, MOVE, UP, CANCEL with x, y and `time_ms`), assembled at `SYN_REPORT` and never at a lone ABS event, for a front that hit-tests (ADR 068's grid). A `BTN_TOUCH` press while a contact is open yields CANCEL for it and no intent from it. `duneos_input_read_ptr()` returns both.

An app opts out with `duneos_input_state_t.touch_gestures_off`: tap, hold and drag then yield no intent, pointer samples are unchanged, and the left-edge swipe still yields `BACK`, the system-wide way back. The hold is a fixed 600 ms; `input.long_ms` does not apply to it.

**6. Screen idle.** `screen_idle.c` swallows the whole contact that woke the screen: the `BTN_TOUCH` press, every ABS and SYN frame, and the release frame. A press arriving while the swallow is open means the release was lost and starts a new, delivered contact.

## Consequences

- Touch is a normal producer on `/dev/input/event0` (E7 stays). `bin/input` prints `ABS`, `SYN` and `TOUCH` lines and a new `bin/intents` prints the intents and pointer samples libinput produces.
- Every GUI app links the larger `libinput.c`; the growth per app is measured with `dbt info` and recorded in the PR, and `dbt system size` gates the three profiles. If a profile loses its margin, the gesture code moves to its own TU that only touch-aware apps list.
- A 64-event ring holds about 160 ms of a drag at 100 frames/s; a slow reader can lose frames, at worst the release. The CANCEL on a new press bounds that to one lost gesture, and deduplicating unchanged frames keeps the rate down.
- The pins are the sources' majority, 22/21, both overridable and both removable: with neither the driver polls. A line that is not routed degrades safely, and the board run (H3) records the verdict in `board.yaml`.
- The I2C HAL waits on the controller with no timeout of its own, so each GT911 transaction runs inside a `liveness_guard` section (`touch/i2c`, 2 s, BRICK-01): a task blocked forever on a stuck SDA reboots the board instead of going unseen. A stuck SDA still wedges the shared bus. `i2cscope`'s sniffer repurposes the bus pins and silences touch while it runs.
- Out of scope: the touch grid front, an on-screen pointer keyboard, the display, multi-touch, GT911 configuration writes or gesture-wake, INT as a sleep wake source (ADR 069).
