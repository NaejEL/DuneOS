# ADR 051 — Screen idle policy: kernel-owned, swallow the waking input

**Status:** Proposed · 2026-12-13 — accepted once PWR-01's two-board run (SPEC-pwr-01-screen-off-idle, "Delivered when") is recorded.

## Context

PWR-01 turns the screen off after a period without input and lights it on the next input. Two facts shape it: every input event already funnels through `drv_input_push_event()` ([ADR 019](019-input-evdev.md)), and the two boards drive the panel differently — the T-Embed through the kernel's `/dev/fb0` (`drv_fb_st7789.c`), the CardPuter from userspace through `libst7789` over `/dev/spi-1` and `/dev/gpiochip0`.

## Decision

**Placement: kernel, against the default of [ADR 009](009-driver-boundary.md).** A userspace daemon cannot watch input without stealing it (the ring is a single-consumer queue), cannot swallow the waking event, and would cost one of the four supervisor slots plus a pool on a no-PSRAM board. The policy must also outlive every app without their cooperation.

**State machine.** `screen_idle.c` is pure (no ESP-IDF, no FreeRTOS), host-tested by `tests/host/test_screen_idle.c`. Entry points: `screen_idle_event()` and `screen_idle_tick()`. States ON/OFF; the clock is milliseconds modulo 2^32. `power.screen_off_s` 0 never turns the screen off.

**Swallow rule.** The input that wakes the screen is dropped: it never enters the ring and never fires `select`, so the launcher does not act on it. Also dropped: `REPEAT` and `RELEASE` of the waking key's code (until its release), and every `INPUT_EV_REL` within 300 ms of the wake (an encoder spin starts with several detents). A press of another code is delivered. The decision is taken in `drv_input_push_event()` inside the existing ring critical section, so it is ISR-safe (the encoder pushes from the PCNT ISR). Accepted orphan: `kb_iomatrix` latches modifiers before injecting, so a waking Fn tap may still change latch state.

**Hardware, one task.** A `duneos_pwr` task (OSAL, 250 ms tick) applies the transitions in task context; an ISR only gives a semaphore. One `klog_i` per transition, none per event. The stack is 2560 B on a backlight-only board (3072 B with the framebuffer driver); the on-board AC12 run must record the `duneos_pwr` stack high-water mark (LEG-37).

**Memory budget.** The task runs during `/dev` init, before `/board.info` samples `heap_free`, so its cost lands in the CardPuter budget of Q5 (4096 B). The stack is sized to what the task calls: 2560 B on a board without `/dev/fb0` (one GPIO write, then `klog_i` with its 256 B line and `vsnprintf`), 3072 B with it (SLPOUT, full repaint through the SPI driver, `klog_i`); `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` is armed project-wide (LEG-37). Cost on the CardPuter: 2560 B stack + about 350 B TCB + about 90 B binary semaphore + heap headers, roughly 3 KB.

- *T-Embed (`CONFIG_DUNEOS_DRV_FB`)*: off = backlight low, `SLPIN`; on = `SLPOUT`, 120 ms, repaint the whole back-buffer, backlight restored to the last level userspace requested (high if none) — all under the fb lock, so no flush overlaps a panel command or starts within 120 ms of `SLPOUT`. While asleep `FB_FLUSH` returns 0 without touching the panel; apps keep drawing into the back-buffer.
- *CardPuter (userspace display)*: backlight only. A kernel `SLPIN` would race `libst7789`'s two-step DC toggle + SPI write. While off the kernel is the sole arbiter of the backlight line: a `/dev/gpiochip0` write to `DUNEOS_DISPLAY_BL_PIN` is recorded, not applied, and the last requested level (high if none) is applied on wake. An app launched while off therefore leaves the screen dark until the first input. Revisit with the spidev migration.

**Configuration.** `board.yaml` `power: { screen_off_s: N }` emits `DUNEOS_POWER_SCREEN_OFF_S`; a board without the key compiles every hook to a no-op. bspgen refuses `N > 0` without `display:` or an input source. Both target boards declare 60.

**Runtime knob.** `INPUT_GET_SCREEN_OFF_S` (0x03) / `INPUT_SET_SCREEN_OFF_S` (0x04) on `/dev/input/event0`, in seconds, gated by the existing INPUT bit. A new ioctl on an existing node does not change a struct layout or an exported symbol: no `DUNEOS_ABI_VERSION` bump ([ADR 042](042-input-intents-in-the-sdk.md) precedent). The set value is not persisted (SETTINGS-02+).

## Consequences

- The countdown runs from input-driver init, including boot.
- A continuously drawing app is turned off like any other; "hold the screen on" belongs to the wake-locks item.
- USB-CDC/UART/telnet keystrokes are not activity.
- A change in runtime behaviour on both boards: LEG-37's two-board run applies.

## Alternatives

- A userspace daemon: rejected above.
- `SLPIN` on the CardPuter too: rejected, the DC/SPI race.
- Dropping only the waking event: a key release or the rest of an encoder spin would reach the launcher.

## Addendum — SETTINGS-04 (2026-12-15)

Wake restores the backlight **level**, not "on": the BL line now belongs to the backlight driver ([056](056-backlight-brightness.md)), `panel_off()`/`panel_on()` go through `backlight_screen_off/on`, and `screen_power_bl_write_allowed()` is gone. `GPIOCHIP_SET_DIR` on the BL line is intercepted as well as `SET_VALUE`, and a `BACKLIGHT_SET` while the screen is off is recorded and does not wake it.

## Addendum — wake locks (2026-12-17)

"Hold the screen on" is the display wake lock of [067](067-wake-locks-and-deep-sleep.md): `/dev/power` with `PM_LOCK_DISPLAY`, released on close or on any app exit. While it is held `screen_idle_tick()` never turns the screen off and input is decided as before; the last release restarts the countdown from the release time, so the screen goes dark one timeout later. Taking the lock while the screen is off does not light it, because an app is not activity. No kernel path takes it by default.
