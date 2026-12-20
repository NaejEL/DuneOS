# ADR 081 — LED triggers: the kernel animates a board's encoder ring from input events

**Status:** Proposed · 2026-12-20 — accepted once the headless run `tests/board/ledring.yaml` passes on the T-Embed and the CardPuter and the owner's visual checks are done (`specs/SPEC-led-ring-01-encoder-ring-feedback.md`).

## Context

The T-Embed's eight LEDs ring its encoder, and nothing in the system reacts to the knob. A turn is only visible on the screen, and the screen is often off. An app cannot do this job alone: it would have to be running, hold the single `/dev/ledstrip0` opener for ever, and be woken on every detent. The feedback is a property of the board, like a keyboard backlight, so the kernel owns it, as Linux does with LED triggers ([019](019-linux-device-interface-semantics.md)).

## Decision

1. **A trigger is a kernel client of the strip.** `ledtrig_input` is called from `drv_input_push_event`, after the screen-power decision, and renders on `/dev/ledstrip<N>`'s own frame path. The hook is ISR-safe: under the input ring's lock it records the turn and asks for the renderer; an ISR cannot arm a timer, so the encoder's ISR wakes the screen-power task through its existing semaphore and that task starts the renderer's OSAL one-shot timer (a task-context event starts it directly). There is no new task and no polling loop; the timer re-arms only while something is moving, outside the lock.
2. **A write open preempts it, an observer does not.** An app that opens the node for writing owns the strip: the trigger stops drawing and resumes when the app closes. `O_RDONLY` opens are observers and take no ownership. Three ioctls (`0x02` `LEDSTRIP_SET_TRIGGER`, `0x03` `GET_TRIGGER`, `0x04` `GET_FRAME`) set the mode and palette, read them back, and read the last frame the trigger produced. `SET_TRIGGER` refuses an unknown mode with `EINVAL` and any mode on a strip that is not a ring with `ENOTSUP`; it restarts the ring from its reference (the head under the board's `offset`, a half-full gauge), so an observer can check the geometry in absolute terms. `GET_TRIGGER` also reports a read-only `claimed` flag, whether the ring holds its transmit channel. The ABI is unchanged (`DUNEOS_ABI_VERSION` stays 14): the ioctls are on a device node, not in the export table.
3. **The geometry comes from the board.** `leds:` gains `ring: {around: <encoder>, offset, direction}`; bspgen validates it and emits `DUNEOS_LEDRING_SIZE`, `DUNEOS_LEDRING_OFFSET` and `DUNEOS_LEDRING_CCW`. A board without a ring has no trigger code and byte-identical generated files.
4. **The effect maths is pure and shared.** `lib/ledstrip/ledring.c` maps detents to pixels and renders five modes: comet, wheel, gauge, rainbow and ambient, plus a press ripple. It is integer-only, host-tested, and fingerprinted by a fixed sequence (`ledring_sum.h`). Colours come from `lib/ledfx`, the colour engine moved out of `sdk/led` so the kernel and apps compile the same files.
5. **The RMT channel is claimed when an effect starts and released a second after it ends**, so the transmit blocks the infrared and sub-GHz emitters need are free at rest. A failed claim skips the effect with one debug-level `klog_d` until a frame succeeds, never an abort, a warning or a log line per event.
6. **Policy lives in preferences, applied by userspace.** `led.ring`, `.mode`, `.palette`, `.level`, `.fx`, `.stops` are read by `sdk/led`'s `led_ring_cfg_load`. Settings alone resolves the palette, with the shared colour engine (a theme palette from the theme's accent, `vif` and category colours through `led_palette16_from_stops` in OKLab, a built-in through `led_palette16_builtin`), stores the whole resolved trigger in `/data/settings/ring.cfg` (the 96-byte palette does not fit a 63-character pref) and applies it whenever its panel opens, a setting changes or the theme is saved. The launcher only reads that file at boot and applies it, and links no colour engine, parser or prefs reader (its flash budget). Until Settings has stored a config the kernel's neutral white stays. The kernel holds the resolved 16-colour palette (`pal[16][3]`), never a name.
7. **The power limits still apply.** The trigger writes through the same `max_brightness` and `max_ma` stage as an app, and a frame is dark whenever the screen is off, in every mode, ambient included: the screen going off blanks a lit ring within the screen policy's tick, and the event that wakes the screen lights nothing.

## Consequences

- Kernel RAM: 205 bytes of `.bss` and no `.data` on a ring board (the linker map), none elsewhere. The trigger and the effect engine are flash (XIP) on a ring board and absent from every other: `CONFIG_DUNEOS_LEDTRIG_INPUT` gates them.
- The launcher gains the preference reader, the palette file reader and the apply call, and no colour engine; the sizes are in [`docs/dev/sdk/led.md`](../dev/sdk/led.md).
- Theme palettes are the engine's own OKLab gradients, the same as an app's.
- `ledbench ring` and `ledbench write` measure the geometry, preemption, the current cap and the per-frame overhead; the figures of a run are recorded in [`docs/dev/sdk/led.md`](../dev/sdk/led.md).

## Alternatives considered

- **An app that holds the strip for the whole session.** It would need to be resident, be woken on every event, and would lock every other LED app out.
- **A kernel effect script language.** More state and more attack surface than five fixed modes with a palette.
- **A new task for rendering.** A task per feature costs a stack the CardPuter cannot spare; a one-shot timer costs nothing at rest.
