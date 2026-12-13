Status: DELIVERED
Blocking questions: none
Files scope: kernel/duneos_kernel/src/drivers/input/drv_input.c, kernel/duneos_kernel/src/drivers/input/drv_input_priv.h, kernel/duneos_kernel/src/drivers/display/*, kernel/duneos_kernel/src/drivers/gpio/drv_gpio.c, kernel/duneos_kernel/src/power/*, kernel/duneos_kernel/include/duneos/input_ioctl.h, kernel/duneos_kernel/include/duneos/screen_idle.h, tools/dbt/magic.py, kernel/duneos_kernel/Kconfig, kernel/duneos_kernel/CMakeLists.txt, tools/duneos-bspgen.py, tools/dbt/tests/test_bspgen_power.py, tests/host/Makefile, tests/host/test_screen_idle.c, tests/host/.gitignore, boards/m5stack-cardputer/board.yaml, boards/lilygo-t-embed-cc1101/board.yaml, docs/adr/051-screen-idle-policy.md, docs/adr/README.md, docs/dev/adding-a-board.md, docs/dev/kernel-internals.md, docs/dev/abi.md, ROADMAP.md
Depends on: none
Priority: 2
Delivered when: on the CardPuter and on the T-Embed, each flashed from the PR branch with `power: { screen_off_s: 60 }`, (1) the screen goes dark between 60 and 62 s after the last input with the launcher idle, and also with a continuously drawing app (waves on the CardPuter, gfx_demo or a game on the T-Embed) in the foreground; (2) a key press (CardPuter), an encoder detent and a button press (T-Embed) each light it again; (3) the waking input has no effect in the launcher (selection unchanged, nothing launched); (4) the screen afterwards shows the current content with no garbage, offset or stuck frame; (5) the next input after the wake acts normally. Results recorded in the PR and in ROADMAP.md's PWR-01 row.
Verified: factory-run-20261213-012514

# SPEC — PWR-01: screen off after inactivity, wake on any input

## Context

PWR-01 is the first item of "2. Power management" in the **Milestone — Finished Xtensa product** of `ROADMAP.md` ("backlight off + ST7789 `SLPIN`, wake on any input"). PWR-02 (light sleep) and PWR-03 (deep-sleep menu) come later; wake locks (`PM_LOCK_DISPLAY`) are a separate milestone item. Branch from `origin/main`.

Facts checked in the code:

- **Every input event goes through `drv_input_push_event()`** (`kernel/duneos_kernel/src/drivers/input/drv_input.c:62`). The CardPuter keyboard (`apps/system/kb_iomatrix`) and the T-Embed buttons (`apps/system/btn_gpio`) reach it through `ioctl(INPUT_INJECT_EVENT)` (`:182`) in task context; the T-Embed encoder calls it **from the PCNT ISR** (`:80-91`). The ring is a single-consumer queue: `input_read()` dequeues (`:119-123`).
- **The two boards drive the display differently.**
  - **T-Embed** (`psram_size_mb: 8`): bspgen emits `CONFIG_DUNEOS_DRV_FB=y`; the kernel owns the panel through `drv_fb_st7789.c` + `st7789_hw.c`; flushes are serialised by `s_lock` (`drv_fb_st7789.c:138,147`). The kernel sets BL (GPIO 21, AW9364 EN) high once at init (`st7789_hw.c:117-119`); no userspace code touches it.
  - **CardPuter** (`psram_size_mb: 0`): **no kernel display driver** (`kernel/duneos_kernel/CMakeLists.txt:189-196`). Apps drive the panel from userspace with `sdk/display/libst7789.c` over `/dev/spi-1` + `/dev/gpiochip0`: DC toggled by a gpiochip ioctl then a separate SPI `write()` (`libst7789.c:84-101`); BL (GPIO 38) low then high on every `open` (`:157`, `:186`); never off on close (`:246-250`).
  - `DUNEOS_DISPLAY_BL_PIN` is generated into the kernel's `board_config.h` for both boards.
- `st7789_hw.c` defines `SLPOUT` (0x11) but not `SLPIN` (0x10).
- bspgen rejects unknown top-level board keys (`KNOWN_BOARD_KEYS`); there is no `power:` key today.
- No other board declares both `display:` and an input source.
- Adding an ioctl to an existing node does not bump `DUNEOS_ABI_VERSION` (`abi.h:8-13`, ADR 042 precedent).

**Placement decision: kernel** (against ADR 009): a userspace daemon cannot observe input without stealing it (the ring is dequeued), cannot swallow the waking event, would cost one of the 4 supervisor slots plus a pool on the no-PSRAM CardPuter, and the policy must outlive every app without their cooperation (criteria 3 and 4). On the CardPuter the kernel cannot safely send panel commands (Q1).

## Scope

1. **Pure inactivity state machine**, no ESP-IDF/FreeRTOS dependency, host-compilable. States at least ON and OFF. Inputs: input event + timestamp (ms), time tick, timeout setting. Outputs: deliver/drop this event; transition to OFF/ON.
2. **Kernel glue.** Each event through `drv_input_push_event()` is submitted to the state machine; a dropped event never enters the ring and never fires `select` notify. An inactivity timer turns the screen off after `screen_off_s`. The wake path never does SPI or a 120 ms wait in ISR context; it defers to task context.
3. **T-Embed (`CONFIG_DUNEOS_DRV_FB`).** Off: BL low, then `SLPIN`. On: `SLPOUT`, ≥ 120 ms before the next panel command, then BL high. Panel commands and `FB_FLUSH`/`FB_FLUSH_RECT` are mutually exclusive under the fb lock. After wake the panel shows the current back-buffer.
4. **CardPuter (userspace display path).** Off/on toggle BL only (Q1). While off, the kernel is the single arbiter of BL: a userspace write to `DUNEOS_DISPLAY_BL_PIN` through `/dev/gpiochip0` is recorded, not applied; on wake the last requested level is applied (Q3).
5. **Board configuration.** New optional top-level `board.yaml` key `power: { screen_off_s: <int ≥ 0> }`, added to `KNOWN_BOARD_KEYS`, unknown sub-keys rejected. bspgen emits `#define DUNEOS_POWER_SCREEN_OFF_S <n>` (absent key → nothing or 0, feature inactive). bspgen refuses `screen_off_s > 0` on a board with no `display:` or no input source. Both target boards declare `screen_off_s: 60` (owner answer Q6).
6. **Runtime knob.** Two new ioctls on `/dev/input/event0` read and set the timeout in seconds (0 disables), gated by the existing INPUT device bit (`fs_perm.c`). No new `/dev` node, no new fs_perm row.
7. **Tests, docs.** Host suite, bspgen pytest; ADR 051 for policy and placement; `docs/dev/adding-a-board.md` ("Power"), `docs/dev/kernel-internals.md`, `docs/dev/abi.md` (new ioctls, no ABI bump); `docs/adr/README.md` index; ROADMAP PWR-01 row.

## Acceptance criteria

- [ ] **AC1 — Host suite.** `tests/host/test_screen_idle.c` is in `TESTS` of `tests/host/Makefile`; `make -C tests/host test_screen_idle && tests/host/test_screen_idle` exits 0. One assertion per case: (a) timeout N s, no event → no OFF at N s − 1 ms, OFF at N s; (b) an event at t < N s restarts the countdown from t; (c) timeout 0 never yields OFF, even after 10× any other timeout; (d) in ON every event is delivered; (e) in OFF the first event of any type yields ON and is dropped; (f) when the waking event is an `INPUT_EV_KEY` press, later `INPUT_VAL_REPEAT`/`INPUT_VAL_RELEASE` of the same code are dropped, and a press of a different code after the wake is delivered; (g) `INPUT_EV_REL` events within the wake grace window (Q2) are dropped, those after it delivered; (h) correct across the `uint32_t` ms wrap (event at 0xFFFFFF00 ms, timeout 1 s → OFF at 0xFFFFFF00 + 1000 mod 2³², not before); (i) changing the timeout restarts the countdown from the change time and does not change the current ON/OFF state.
- [ ] **AC2 — The unit is pure.** The state-machine source compiled by AC1 includes no `freertos/`, `esp_`, `driver/` or `board_config.h` header; the same file is compiled into the kernel (CMakeLists lists it, the host Makefile builds it from its kernel path).
- [ ] **AC3 — bspgen pytest.** `tools/dbt/tests/test_bspgen_power.py` passes under `python -m pytest tools/dbt/tests -q`, writes every fixture into `tmp_path`, never reads a gitignored path (LEG-38), and asserts: `power: {screen_off_s: 60}` on a display+input fixture → `#define DUNEOS_POWER_SCREEN_OFF_S 60`; `0` → `0`; no `power:` → absent or `0`; bspgen exits non-zero with a message naming the key for a negative value, a non-integer, an unknown sub-key (`power: {screen_of_s: 30}`), and `screen_off_s > 0` on a fixture without `display:` or without any of `keyboard_matrix`/`buttons`/`encoder`.
- [ ] **AC4 — Both target boards declare the key.** The tracked CardPuter and T-Embed `board.yaml` contain `power:` with `screen_off_s: 60`; no other board file changes.
- [ ] **AC5 — Builds and symbols.** The kernel build passes for `m5stack-cardputer` and `lilygo-t-embed-cc1101` (bspgen re-run, full clean between) with no new warning in touched files. `xtensa-esp32s3-elf-nm` of each kernel ELF shows the state machine's entry point (named in ADR 051) — the "guard behind a `#if CONFIG_*`" lesson. On the T-Embed build, `objdump -d` of the off function references the `SLPIN` command path.
- [ ] **AC6 — Boards without the feature are untouched.** `esp32s3-qemu` builds, and `dbt test --qemu` is as green as on `origin/main`.
- [ ] **AC7 — Runtime knob.** `input_ioctl.h` defines GET and SET commands not colliding with `0x01`/`0x02`; `DUNEOS_ABI_VERSION` unchanged; `docs/dev/abi.md` documents both and why there is no bump. On the board: SET 5 from an app holding the INPUT bit → dark ~5 s after the last input; SET 0 → on for more than 60 s; GET returns the last set value or the board default after boot.
- [ ] **AC8 — Swallowing does not leak through select/poll.** A dropped waking event does not make `/dev/input/event0` readable (host suite covers the decision; on the board the launcher does not move or launch on the waking input).
- [ ] **AC9 — CardPuter BL arbitration.** While off, launching a display app without input (`run gfx_demo` from the USB shell) leaves BL off; the first key press turns it on and shows that app's content.
- [ ] **AC10 — T-Embed drawing integrity.** With a continuously flushing app, no `FB_FLUSH` is in progress while `SLPIN`/`SLPOUT` are sent and none starts within 120 ms of `SLPOUT` (both under the fb lock, reviewed in the PR). On the board, no torn or shifted frame after 10 off/on cycles.
- [ ] **AC11 — Traceable transitions.** Each OFF and ON transition writes one `klog_i` line; nothing per event. After one off/on cycle, `klog` on the CardPuter shell shows exactly one line of each.
- [ ] **AC12 — Memory budget (CardPuter).** The PR records boot `heap_free` from `/board.info` for `origin/main` and the branch; the difference is ≤ 4096 B.
- [ ] **AC13 — Docs in sync.** `docs/adr/051-screen-idle-policy.md` (kernel placement vs ADR 009, swallow rule, per-display-path behaviour, no ABI bump), listed in `docs/adr/README.md`; `docs/dev/adding-a-board.md` "Power" documents `power.screen_off_s`; `docs/dev/kernel-internals.md` describes the mechanism; ROADMAP PWR-01 row links the spec and states the board-run status. If another ADR took number 051 first, use the next free number.
- [ ] **AC14 — Gates.** `python -m pytest tools/dbt/tests -q` and `dbt test` green, test count floor not lowered.

## Out of scope

CPU light/deep sleep, `CONFIG_PM_ENABLE`, tickless idle (PWR-02/03); brightness, PWM/LEDC, dimming before off (SETTINGS-04); a persisted timeout and its Settings UI (SETTINGS-02+); wake locks / "hold the screen on" (a drawing app is turned off like any other — recorded for the wake-locks item); publishing screen state to apps; USB-CDC/UART/telnet keystrokes as activity; changing `libst7789.c`; hand-editing bspgen outputs; any change to `abi.h`, the API table or exports; interrupt-driven input scanning (Phase 31).

## Risks

- **LEG-37:** changes runtime behaviour on both boards (timer, possibly a task, frames on the input path) → two-board run before merge; `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` stays armed.
- **ISR context:** the encoder pushes from the PCNT ISR; no SPI, mutex or 120 ms delay reachable from there; the drop decision must be ISR-safe, in or next to the existing critical section.
- **CardPuter DC/SPI race:** DC toggle and SPI write are two syscalls in libst7789; a kernel panel command between them would corrupt the stream — hence BL only (Q1).
- **BL ownership on the CardPuter:** without Scope 4's arbitration, an app opened while off lights the screen while the state machine believes OFF; the next keystroke would be swallowed on a lit screen.
- **Orphan events:** dropping a press without its release/repeats; `kb_iomatrix` latches modifiers in userspace before injecting, so a waking Fn tap may still change latch state. Accepted, documented in ADR 051.
- **Encoder noise** may wake the screen spuriously — a board-run quality signal, not fixed here.
- **Heap on the CardPuter** (~50-80 KiB free): see AC12.
- **OSAL-02 is in flight** and purges `freertos/*.h` from core files: new timer/task code under `src/power/` should use `duneos/osal.h` primitives.
- **Shared SPI2 on the T-Embed:** panel commands use the existing device handle under ESP-IDF's bus lock and must also hold the fb lock (AC10).

## Open questions

- Q1 — CardPuter: `SLPIN`/`SLPOUT` too, or backlight only?
  Default: backlight only — BL is the dominant draw, a kernel panel command races libst7789's two-step DC+write, and making libst7789 cooperate defeats kernel placement. Revisit with the spidev migration (milestone item 5).
  Answer: default.
- Q2 — Which events does the wake swallow beyond the waking event?
  Default: the waking event, the repeats and release of the same key code, and every `INPUT_EV_REL` within a compile-time 300 ms grace window.
  Answer: default.
- Q3 — CardPuter: which BL level is restored on wake?
  Default: the last level userspace requested, high if none since boot.
  Answer: default.
- Q4 — Ship the runtime knob now?
  Default: yes, GET/SET ioctls on `/dev/input/event0` (no ABI bump, no new node; enables AC7 without reflashing).
  Answer: default.
- Q5 — Memory budget on the CardPuter?
  Default: ≤ 4096 B of boot `heap_free` (AC12).
  Answer: default.
- Q6 — Default `screen_off_s` per board?
  Default: 30 on both.
  Answer: 60 s on both boards (owner, 2026-12-13).
- Q7 — Does the countdown run during boot?
  Default: yes, from input-driver init.
  Answer: default.
