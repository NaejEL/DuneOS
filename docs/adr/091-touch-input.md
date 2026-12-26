# ADR 091 — Touch input

Status: Proposed 2026-12-26. Builds on [ADR 019](019-linux-device-interface-semantics.md) (Linux device semantics), [ADR 042](042-input-intents-in-the-sdk.md) (intents in the SDK), [ADR 051](051-screen-idle-policy.md) (screen idle) and [ADR 069](069-event-driven-input-and-light-sleep.md) (interrupt-driven input).

## Context

A watch has a touch screen and one button. The apps know intents, not positions, and must work with a finger as they are.

## Decision

1. **The kernel reports positions, Linux's way.** The controller's driver pushes `BTN_TOUCH`, `ABS_X` and `ABS_Y` into `/dev/input/event0`, in screen pixels whatever the rotation. One finger, no multi-touch codes, no `SYN_REPORT` (ADR 019 has none).
2. **The interrupt starts the reading.** One kernel task serves the input chips that need a bus transfer. It sleeps while nothing is touched and reads every 15 ms while a finger is down.
3. **Pending positions merge in the ring.** The first position after a press and the newest one are kept, so a slow app sees neither an overflow nor a swipe turned into a tap.
4. **The gestures are in `libinput`.** Tap is VALIDATE, a vertical swipe PREV/NEXT, a horizontal one ALT_PREV/ALT_NEXT, a swipe from the left edge BACK, a long press MENU. A swipe gives one step at once and one more every 32 px. An app may follow the finger itself (`touch_follow`), as the launcher does.
5. **A board without touch pays nothing.** `DUNEOS_HAVE_TOUCH` comes from `board.yaml` and compiles the gestures out.
6. **A touch that wakes the screen does nothing else.** `BTN_TOUCH` goes first, so the screen policy swallows the press and its release.

## Consequences

- A tap acts on the selected item, not on the one under the finger, except in the launcher. A list that selects by position reads `st.touch`.
- Another controller is one driver file and one row in `board_facts.TOUCH_TYPES`, which also says how its glass is turned on the panel.
- The panel's power chip is a kernel driver that writes only the panel's supply. `/dev/i2c-0` answers `EBUSY` to a write to it, because a wrong register cuts the CPU's supply.

## Alternatives

- **Gestures in the kernel, or the controller's own.** The position would be lost to the apps that want it.
- **A second `/dev/input/event1`.** Every reader would have to watch two files.
