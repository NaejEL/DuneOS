Status: APPROVED (owner, 2026-12-18) — every open-question default taken
Blocking questions: none
Files scope: kernel/duneos_kernel/src/drivers/input/**, kernel/duneos_kernel/src/drivers/gpio/drv_gpio.c, kernel/duneos_kernel/include/duneos/gpio_ioctl.h, kernel/duneos_kernel/include/duneos/hal_encoder.h, kernel/duneos_kernel/include/duneos/hal_gpio.h, kernel/duneos_kernel/src/power/screen_power.c, kernel/duneos_kernel/src/power/screen_power.h, kernel/duneos_kernel/src/init.c, kernel/duneos_kernel/CMakeLists.txt, kernel/duneos_kernel/Kconfig, arch/xtensa_esp32s3/hal/hal_encoder.c, arch/xtensa_esp32s3/hal/hal_gpio.c, tools/duneos-bspgen.py, tools/dbt/boardgen.py, apps/system/btn_gpio/**, apps/system/kb_iomatrix/**, profiles/**, boards/*/board.yaml, tests/host/**, tools/dbt/tests/**, docs/adr/069-event-driven-input-and-light-sleep.md, docs/adr/README.md, docs/dev/**, ROADMAP.md, CHANGELOG.md
Depends on: nothing unmerged (PWR-01 / ADR 051 screen idle, merged)
Delivered when: the board run (AC9) passes on the CardPuter and the T-Embed.

# SPEC — INPUT-ISR-01: event-driven input, sleep-ready while the screen is off

## Context

Measured on origin/main @ da107327.

How each input source runs today:
- **CardPuter keyboard.** `apps/system/kb_iomatrix` scans the 4×14 matrix every `SCAN_PERIOD_MS` 10 (`kb_iomatrix.c:42, 420`).
  - Each scan is 8 decoder outputs × (3 `GPIOCHIP_SET_VALUE` + 7 `GPIOCHIP_GET_VALUE`), i.e. 80 ioctls (`:311-320`), 100 times a second, for as long as the board is on.
  - The matrix hardware cannot raise "any key" as an interrupt: `row_select_pins: [8, 9, 11]` are the three address inputs of a 74HC138 with no enable line in `board.yaml` (`boards/m5stack-cardputer/board.yaml:163-164`), so exactly one row is driven low at a time. ADR 067 ("Why not the CardPuter's matrix") reached the same conclusion for deep sleep.
- **T-Embed buttons.** `apps/system/btn_gpio` polls `DUNEOS_BTN_GPIO_PINS` every 10 ms (`btn_gpio.c:37, 57-74`), i.e. 100 wakes a second. The pins reach only the app's `board.h` (`tools/dbt/boardgen.py:129-136`); the kernel's `board_config.h` carries only `DUNEOS_HAVE_BTN_GPIO` (`duneos-bspgen.py:844`).
  - Long-press (`long_ms`, `intent_long`) is resolved in the SDK from event timestamps (`sdk/input/libinput.c:192-204`), not in the daemon.
- **T-Embed encoder.** It already runs on interrupts: the PCNT watch-point callback (`arch/xtensa_esp32s3/hal/hal_encoder.c:80`) pushes `REL_WHEEL` events through `drv_input_push_event`, which is ISR-safe (`drv_input.c:63-107`).
  - The unit is enabled once and never stopped (`hal_encoder.c:168-170`).
  - Under `CONFIG_PM_ENABLE`, ESP-IDF's PCNT driver holds `ESP_PM_APB_FREQ_MAX` from `pcnt_unit_enable` (`esp-idf v6.0.1 components/esp_driver_pcnt/src/pulse_cnt.c:403-406`, with the lock type chosen at `:1005-1016`). Any held lock forbids light sleep (`components/esp_pm/pm_impl.c:547-558`), so the T-Embed would never sleep. PCNT is also clock-gated in light sleep, so edges are lost.
  - The GPIO polling fallback (`hal_encoder_fallback.c:84`, 2 ms) is a weak symbol that the ESP32-S3 build does not link.
- **gpiochip edge events.** `GPIOCHIP_SET_IRQ` exists (`drv_gpio.c:146`) and feeds one global 512-entry ring shared by every reader of `/dev/gpiochip0` (`drv_gpio.c:17-26`). No in-tree app arms it.
- **Screen idle (ADR 051).** `screen_power_decide` swallows the first input after the screen went off (`drv_input.c:76`). Whatever wakes the chip from a later light sleep is therefore never delivered as a key or detent.
- **Who runs what.** `btn_gpio` runs on the T-Embed only (`profiles/t-embed-full/profile.yaml:28`). `kb_iomatrix` runs on the CardPuter profiles. The CardPuter has no `buttons:`.

## Scope

1. **ADR 069** "Event-driven input and automatic light sleep", section *Input*, created by this spec. PWR-02 adds its own section later.
2. **Sleep-ready state.** Every input source has a "sleep-ready" state that it enters when the screen goes off (ADR 051 transition) and leaves on the first input or when the screen comes back on. In that state:
   - it holds no ESP-IDF PM lock;
   - every line that can carry an input is armed as a level wake source through a HAL seam (no `esp_` identifier in `kernel/duneos_kernel/src`);
   - a wake from it reaches `screen_power` as input.
3. **Buttons.** Buttons become kernel-side and interrupt-driven. A press or release is pushed into `/dev/input/event0` from the interrupt path, with the same codes `btn_gpio` injects today and debounce done from timestamps. `btn_gpio` is retired from the profiles. bspgen emits the button pins into the kernel's `board_config.h`.
4. **Encoder.** In the sleep-ready state the PCNT unit is disabled and A/B are armed as wake lines. Leaving that state re-enables counting with the position reconciled, so the knob counts one event per detent again from the second detent on. The first detent is the one ADR 051 swallows.
5. **CardPuter keyboard.** The scan stays periodic, because the hardware forces it (ADR 069 records why). Its cost per scan drops: at most 16 gpiochip calls per full scan instead of 80, at the same 10 ms period. A slower idle cadence is not decided here (Q2).
6. **Held-key backstop.** A key held down is seen even if the edge or wake path failed. The kernel re-reads the wake lines on an existing periodic kernel timer and treats an active line as input. This is the recovery path on a board that cannot be reset (BRICK-01).
7. **Safe boot.** After a safe boot (`init.c:175-201`) nothing enters the sleep-ready state.

## Acceptance criteria

- [ ] AC1 — The host test `tests/host/test_button_debounce.c` passes under `make -C tests/host test`. It covers a pure debounce/edge function: a bounce shorter than the debounce window emits nothing; a clean press and release emit exactly PRESS then RELEASE with their timestamps; a press held across the window emits one PRESS.
- [ ] AC2 — The host test `tests/host/test_input_sleep_ready.c` covers the pure sleep-ready decision. It enters on SCREEN_IDLE_TO_OFF and not on any other transition. It leaves on input and on SCREEN_IDLE_TO_ON. It never enters when the safe-boot flag is set.
- [ ] AC3 — `test_enc_replay.c` (or a new `test_enc_reconcile.c`) feeds the reconcile function with:
  - the A/B levels saved at entry;
  - the levels read at exit;
  - a PCNT count that missed those transitions.
  
  Then 10 detents turned after exit yield exactly 10 `REL_WHEEL` events of the right sign, for both directions and for `counts_per_detent` 2 and 4.
- [ ] AC4 — A pytest test (`tools/dbt/tests/test_input_isr.py`) regenerates into `tmp_path`, per LEG-38, never reading a gitignored file:
  - bspgen for the T-Embed board writes the button pins and codes into the kernel `board_config.h`;
  - no file under `profiles/` lists `btn_gpio`.
- [ ] AC5 — `test_sdk_boundary.py` and `dbt port-inventory --check` pass. `grep -rn "esp_\|pcnt_\|gpio_wakeup" kernel/duneos_kernel/src/drivers/input kernel/duneos_kernel/src/power` returns nothing new.
- [ ] AC6 — `test_ram02_static_ram.py` passes (no new IRAM ISR allocates). The PR states the static RAM added, and adds no new task. `dbt system size` passes for `cardputer-release` and `t-embed-release`.
- [ ] AC7 — `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for `m5stack-cardputer` and `lilygo-t-embed-cc1101`, and `python3 tools/dbt.py buildall` passes.
- [ ] AC8 — A pytest test asserts that `kb_iomatrix.c` performs at most 16 gpiochip ioctl calls per full scan. If a bulk gpiochip ioctl is added for this, `tests/host/test_gpio_bulk.c` covers it, its value is appended to `gpio_ioctl.h`, and `duneos_api_t` is unchanged.
- [ ] AC9 — Board run (LEG-37), one table in ROADMAP §6, on both boards:
  - (a) All keys and buttons and the knob work as before (the INPUT-03 checklist).
  - (b) With the screen off: one press, one key, or one detent lights the screen and is swallowed. The next 10 detents give 10 carousel steps.
  - (c) T-Embed: `klog` shows no `enc`/`input` error after 20 screen-off/on cycles.
  - (d) A key held for 2 s with the screen off lights it even if (b) was skipped.

## Out of scope

- `CONFIG_PM_ENABLE`, tickless idle, lock mapping and USB (PWR-02).
- Deep sleep and the wake pin (PWR-03).
- Waking on the CardPuter matrix.
- Intents (ADR 042) and the event format.
- `DUNEOS_ABI_VERSION`.
- Hand-edited generated files.
- `hal_encoder_fallback.c` behaviour on other architectures.

## Risks

- **Interrupt storm.** A level wake source left enabled while awake fires continuously and trips the interrupt watchdog: a reboot loop on a board that cannot be reset. The held-key backstop and safe boot (scope 6 and 7) are the way out.
- **Recovery pin clash.** GPIO6 is both a button and the T-Embed's recovery pin (`board.yaml:250`). Arming it must happen after `recovery_pin_held()`.
- **Retiring `btn_gpio` frees an app slot and stack.** Apps that `open` it by name, or `init.yaml` files on SD that list it, must tolerate its absence.
- **Encoder reconcile is ambiguous** when more than one transition happened while parked. This is harmless only because ADR 051 swallows the first detent.
- **LEG-37.** This changes what both boards link. The board run is mandatory before merge.

## Decided questions (owner took every default, 2026-12-18)

- Q1 — Buttons: (a) kernel-side interrupts next to the encoder, `btn_gpio` retired; (b) `btn_gpio` on `GPIOCHIP_SET_IRQ` with a per-fd line filter; (c) keep polling.
  Default: (a). It removes one task and slot. The global gpiochip ring cannot be a private wake source, and (b) would make the gpiochip path hold the CPU under PWR-02 (any armed line must, since edges are lost in light sleep). This partly reverses 24-debt #5 for buttons only, as the encoder already lives in the kernel.
- Q2 — CardPuter idle cadence: (a) keep 10 ms always; (b) a slower board-declared idle period with 10 ms while a key is down.
  Default: (a). PWR-02's measurement decides whether (b) is worth the risk of missing a tap.
- Q3 — How the scan reaches 16 calls: (a) a bulk gpiochip ioctl (set N lines / read N lines in one call); (b) leave it to the Builder.
  Default: (a), with values appended to `gpio_ioctl.h`, no ABI bump (ADR 056 precedent).

## Headless board runs after the merge with main (orchestrator, 2026-12-23)
Tree 18312f56 (origin/main 4545f527 merged). Boots are `reboot`s, not power cycles.
- M5Stack Core (`m5stack-core-default`): `smoke.yaml` 8/8 ×3, `m5core-01.yaml` 21/21, `profile-groups-m5.yaml` 9/9; boot-stack margin 1260 B.
- CardPuter (`cardputer-default`): `smoke.yaml` 8/8 ×3; after 80 s without input `screen off` is logged, `btn_gpio` is not in `ps`, no input driver error; boot-stack margin 1096 B.
- T-Embed (`t-embed-default`): `smoke.yaml` 8/8 ×3; after 80 s without input `screen off` is logged, `btn_gpio` is not in `ps`, no input driver error; boot-stack margin 1192 B.
- Open, needs a person: AC9 (a)-(d) on the CardPuter and the T-Embed, the recovery key at power-on on the T-Embed, the three buttons of the M5.
