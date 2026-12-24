# ADR 069 — Event-driven input and automatic light sleep

**Status:** Proposed · 2026-12-18 — accepted once INPUT-ISR-01's two-board run (SPEC-input-isr-01, AC9) is recorded. This ADR is written in sections: **Input** is INPUT-ISR-01; the sections for automatic light sleep (PWR-02) are added by that spec.

## Input

### Context

Light sleep needs every input source to be able to stop costing CPU while the screen is off, and to wake the chip when it is used. Before this change none could:

- the CardPuter keyboard daemon scanned the matrix every 10 ms, 80 `/dev/gpiochip0` ioctls per scan;
- the T-Embed button daemon woke 100 times a second to read two pins;
- the T-Embed encoder runs on interrupts, but ESP-IDF's PCNT driver holds the APB frequency lock from `pcnt_unit_enable`, and any held lock forbids light sleep. PCNT is also clock-gated in light sleep, so the edges are lost.

### Decision

**Buttons are kernel-side and interrupt-driven, next to the encoder; the `btn_gpio` daemon is retired.** `src/drivers/input/btn_irq.c` arms an edge interrupt on each declared pin. The interrupt opens a debounce window (`btn_debounce.c`, pure, host-tested: a level change is believed once the line has held it for the window, and the event carries the edge's own timestamp), a one-shot timer confirms it, and the press or release goes into `/dev/input/event0` with the codes the daemon injected (derived from the button's `intent:`). Long-press resolves from the same intervals as before. bspgen now emits the pins, codes and active levels into the kernel's `board_config.h`; the app's `<duneos/board.h>` no longer carries them. A userspace daemon was rejected because the gpiochip edge ring is shared by every line request and cannot be a private wake source, and because it would keep a slot, a stack and a task resident for two pins.

**Sleep-ready.** Every source has a sleep-ready state, entered when the screen goes off (the ADR 051 transition) and left on the first input or when the screen comes back (`input_sleep.c`, pure, host-tested). A safe boot never enters it. In it a source holds no power-management lock, and every line that can carry an input is armed as a level wake source through the GPIO HAL (`duneos_hal_gpio_wake_arm`, no ESP-IDF identifier in the kernel's input code):

- *Buttons*: the edge interrupt becomes a level interrupt on the active level whose handler masks the line first, so a button held down cannot storm the CPU; the line stays armed as a wake source. On leaving, the edge interrupt returns and a button found held is adopted silently: its release is swallowed, so a consumer never sees a release it has no press for.
- *Encoder*: the PCNT unit is stopped and disabled (releasing its lock) and A and B are armed to wake on the level opposite to the one they had. On leaving, the decoder is re-seated by `enc_reconcile.c` (pure, host-tested) from the A/B levels saved at entry and those read at exit, then counting restarts. More than one transition while parked is ambiguous; the first detent after a wake is swallowed by ADR 051, which is what makes that harmless.

**A wake from sleep-ready reaches the screen policy as input.** The `duneos_pwr` task's existing 250 ms tick re-reads the wake lines while a source sleeps and, on an active line, feeds the policy a synthetic input event (which wakes the screen, and whose grace window swallows the rest of a knob turn). This is the held-key backstop: a key held down is seen even if the edge or the wake failed, which matters on a board that cannot be reset (BRICK-01). It adds no task and no timer.

**The CardPuter keyboard keeps its scan.** The matrix is read through a 74HC138 row decoder with no enable line, so exactly one row is driven low at a time and "any key" cannot be raised as an interrupt (ADR 067 reached the same conclusion for deep sleep). The scan stays periodic at 10 ms, and a slower idle cadence is deliberately not decided here: it risks a missed tap and belongs to the light-sleep measurement. What changes is its cost. The three row-select lines are one GPIO v2 line request and the columns another ([084](084-sysfs-and-proc-attribute-tree.md)), and `GPIO_V2_LINE_SET_VALUES_IOCTL` / `GPIO_V2_LINE_GET_VALUES_IOCTL` set or read a whole request, so a full scan is 8 decoder outputs times one set and one read (16 ioctls) instead of 80. The two bulk `GPIOCHIP_*` ioctls this change first added for the same purpose are dropped: ADR 084 removed that family, and the v2 request already does the job. No `DUNEOS_ABI_VERSION` bump. The CardPuter therefore never enters a sleep-ready state for the keyboard; waking on the matrix is out of scope.

**Recovery pin.** GPIO6 is both a T-Embed button and the recovery pin. The buttons are armed from `duneos_init_load()` after `recovery_pin_held()` has run, never from driver init.

### Consequences

- One app slot, one task and one stack fewer on the T-Embed (`btn_gpio`); no new task anywhere. Static RAM added: the debounce state, one static timer and the sleep flags.
- An `init.yaml` that still lists `btn_gpio.dap` fails to launch one service and logs it; nothing else depends on it.
- A level wake source left armed while awake would fire continuously. The handlers mask first, and the arming only happens in sleep-ready, which a safe boot never enters.
- A change in what both boards link and in interrupt behaviour: LEG-37's two-board run applies.

### Alternatives

- Buttons on the gpiochip's userspace edge events: rejected above.
- Keep polling the buttons: rejected, it is the cost this removes.
- A slower matrix scan while idle: left to the light-sleep measurement.
