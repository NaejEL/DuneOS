Status: APPROVED (orchestrator, owner request 2026-12-20; drafted by factory-planner)
Blocking questions: none
Priority: 2
Files scope: specs/SPEC-led-02-bala-status-bars.md, boards/m5stack-core/board.yaml, boards/m5stack-core/ram_budget.yaml, tools/duneos-bspgen.py, tools/dbt/boardgen.py, tools/dbt/board_facts.py, tools/dbt/capabilities.py, tools/dbt/magic.py, apps/user/bala/**, apps/user/bala_leds/**, apps/system/bala_safe/**, apps/user/ledbench/**, sdk/led/**, profiles/m5stack-core-led/**, arch/xtensa_esp32s3/hal/hal_ledstrip.c, kernel/duneos_kernel/src/drivers/led/**, tests/host/Makefile, tests/host/.gitignore, tests/host/**, tests/board/**, tools/dbt/tests/**, .github/workflows/ci.yml, docs/dev/**, docs/user/**, docs/adr/077-addressable-led-strip-node.md, mkdocs.yml, ROADMAP.md, project/roadmap/**, project/port-inventory.md, CHANGELOG.md, .knowledge/**
Scope limits: `sdk/led/**` only for the Q15 effect-subset entry (existing callers byte-for-byte unchanged); `arch/xtensa_esp32s3/hal/hal_ledstrip.c` and `kernel/duneos_kernel/src/drivers/led/**` only for a plain-ESP32 defect (Q16); `tools/dbt/magic.py` only for the vocabulary rows the new generated macros need; `.knowledge/**` only through the commit hook.
Depends on: LED-01 (merged: `/dev/ledstrip<N>`, ADR 077, `sdk/led`, `ledbench`), M5CORE-01 (merged, PR #265), BALA-01 (merged, PR #270). Not on BALA-02 or LED-RING-01 (see "Ordering").
Delivered when: the verifier approves AC1-AC20 and AC22-AC23; before merge the orchestrator runs the headless script of AC18 on the M5Stack Core (`/dev/ttyUSB0`, profile `m5stack-core-led`) and the three cold boots of AC19, and both pass (LEG-37: first plain-ESP32 kernel to link the strip driver and the RMT HAL). The owner's visual session (AC21) may still be pending at merge; it is then listed in ROADMAP.md §6 "Pending board runs", and LED-02 is ticked `[x]` only once it passed.

Not in scope: `kernel/duneos_kernel/include/duneos/abi.h`, `kernel/duneos_kernel/src/symbols.c`, every bspgen/boardgen output (`sdkconfig.board`, `board_config.h`, `partitions.csv`, `idf_target.txt`, `_board.h`), `dependencies.lock`, every `boards/<name>/**` other than `m5stack-core`, `profiles/m5stack-core-default/**` and every other existing profile, `sdk/ui/**`, `lib/ledstrip/**`, `apps/user/leds/**`, in `apps/user/bala/` the controller/estimator/model/gains/trick/command files (`bala_ctrl.*`, `bala_est.*`, `bala_model.*`, `bala_gains.h`, `bala_trick.*`, `bala_cmd.*`; LED-02 only reads their public struct fields), `arch/riscv32/**`, `sdkconfig.defaults`.

# SPEC — LED-02: the M5Bala's SK6812 bars show the balancing robot's state

## Context

**The need.** Owner, 2026-12-20: on the M5Stack Core balancing robot (M5Bala), the two SK6812 LED bars should show the robot's state while `bala` runs. LED-02 is recorded open in `project/roadmap/apps.md:36` ("the M5Bala's SK6812 bars on the M5Stack Core and the plain-ESP32 benchmark numbers"); `specs/SPEC-led-01-addressable-leds.md` ("LED-02 (follow-up)") also lists the bench check, the `leds:` entry, the plain-ESP32 kernel build, the board run and the plain-ESP32 benchmark column.

**What exists on `origin/main` (5937e080).**
- **Strip stack (LED-01, ADR 077).** `/dev/ledstrip<N>` (`drivers/led/drv_ledstrip.c`): one opener, permission GPIO, RMT claimed at `open()` and released at `close()` after one black frame, nothing claimed at boot, `.bss` `3 × size` B twice per strip. `arch/xtensa_esp32s3/hal/hal_ledstrip.c`: RMT TX at `LEDSTRIP_RMT_RES_HZ` 20 MHz, `mem_block_symbols = SOC_RMT_MEM_WORDS_PER_CHANNEL`, streaming simple encoder, finite wait. `sdk/led`: 17 effects in `led_fx.h`, among them `LED_FX_LEVEL` (positional palette, peak marker in `color[1]`), `LED_FX_STATUS` (`LED_STATUS_OK/BUSY/WARN/ERROR`), `LED_FX_BREATHE`; `led_segment_t {start, len, reverse}`; palettes; `led_strip.h` (`led_strip_t` carries `3 × LED_STRIP_MAX_PIXELS`, 768 B at the default 256). `led_fx_render()` dispatches every effect from one `switch` (`sdk/led/led_fx.c:463-485`), so linking it pulls all 17 effects into an app. `apps/user/ledbench` (`frames`, `capped`, `cap`, `busy`, `rmt`, `math`) and `tests/board/ledstrip.yaml`. `docs/dev/sdk/led.md:264-` has a benchmark table with T-Embed and CardPuter columns only. (The orchestrator's board run of 2026-12-20 measured those columns; LED-RING-01 AC21 records them.)
- **Plain ESP32 and the HAL.** `arch/xtensa_esp32s3/arch.cmake` also serves the plain ESP32 (its guard accepts `DUNEOS_ARCH xtensa_esp32` and every Xtensa IDF build) and adds `hal_ledstrip.c` under `CONFIG_DUNEOS_DRV_LEDSTRIP` (`:64-66`); `arch/xtensa_esp32/arch.cmake` adds only Ethernet. No plain-ESP32 board declares a strip, so the HAL has never been compiled or run on an ESP32 with the driver enabled. The plain ESP32 has 64 RMT symbols per channel and 8 channels.
- **The board (`boards/m5stack-core/board.yaml`).** Plain ESP32, no PSRAM, 16 MB flash. Pins: UART0 1/3; SPI3 23/19/18 with SD CS 4; display CS 14, DC 27, RST 33, BL 32; I2C 21/22; buttons 39/38/37; `hold_low_pins: [25]` (speaker amp input). No `leds:`. GPIO15 is used by no section. bspgen lists GPIO15 in `ESP32_STRAPPING_PINS` (`tools/duneos-bspgen.py:796`); only `hold_low_pins` refuses strapping pins, `validate_leds` (`:945-1005`) does not. `LED_KEYS` has no segments sub-key.
- **The balancing app (`apps/user/bala`).** Control thread: `bala_run.c` `control_main`, pthread, 8 KiB stack, default attributes (ESP-IDF pthread default priority; `CONFIG_PTHREAD_TASK_PRIO_DEFAULT` not overridden). Control period 10 ms at `rate = 100` (`bala_conf.c:10`); overrun = `dt > 1.5` periods, `BALA_FAULT_DT` at 2.5 periods (`bala_ctrl.h`). The main task runs at `DUNEOS_APP_TASK_PRIORITY` 2 (`supervisor.h:43`), waits in `duneos_input_select` with `TICK_US` 100 ms, repaints at most 5 Hz (`bala_ui.h`), writes `/tmp/bala.txt` every 500 ms. Control thread and UI share `bala_run_snap_t` under `r->mu`, held only for the copy. Modes `BALA_CALIB`, `IDLE`, `ARMING`, `RUN`, `FALLEN`, `FAULT`; faults `BALA_FAULT_DT`, `I2C`, `RUNAWAY`; flags `motors_on`, `gains_failed`, `failed`, `wheel_busy`, `trick_running`; tilt `est.lean`, trim `bala_ctrl_trim_deg`, references `bala_ctrl_t.v_ref` / `.rate_cmd`, arming timer `.arm_t` over `cfg.arm_s`. bala does not read the battery; `battery_daemon` (IP5306, 25 % steps) publishes `battery_info_t {percent, status}` at `/tmp/battery` (`ambient.h:24`). Manifest permissions 877 (GPIO included), `heap_size: 32768`. At 35.3 KB of code bala does not load beside the launcher (the board script stops it, ROADMAP §6 BALA-01). `tools/dbt/tests/test_bala_board_scripts.py` fails any board step running `bala` with an argument other than `probe …`.
- **`bala_safe`** zeroes the base at boot and holds only I2C.
- **BALA-02** (draft, waits on APP-DATA-01): a remote state machine (off, waiting for network, listening, driver connected), a 2000 ms driver lease, extensions to `/tmp/bala.txt` and the status JSON; its Files scope includes `apps/user/bala/**`.
- **LED-RING-01** (in flight): a kernel input trigger only on a strip with `ring:`; write opens stay single and preempt the trigger, read-only opens become observers; it also extends `LED_KEYS`/`validate_leds`.

**Hardware facts for the bars.** The repository holds no vendor source for them. The owner said on 2026-12-20 that the robot's base is that M5GO-type bottom (two SK6812 bars), so the values below are the expected ones, but every fact below is **to be confirmed by the owner on the bench** (AC21 a), and the `board.yaml` comments say so until then.

| Fact | Value used | Status |
|---|---|---|
| Data pin | GPIO15 via the M-Bus | to be confirmed (reported for the M5GO/FIRE bottom) |
| Count | 10, one chain, 5 per side | to be confirmed |
| Chip and order | SK6812 RGB (not RGBW), GRB | to be confirmed |
| Left/right indices, index 0 end | left 0-4, right 5-9, index 0 at the bottom | to be confirmed |
| GPIO15 free on this board | no section claims it | verified (`board.yaml`) |
| GPIO15 is a strapping pin (MTDO) | an LED data input does not pull it | strapping verified (`duneos-bspgen.py:796`); boot effect checked by AC19 |

### Design decisions (each is the default of an open question)

1. **One strip, two segments, in `board.yaml`:** `{ id: bars, type: sk6812, pin: 15, size: 10, order: grb, max_ma: 100, segments: [{name: left, start: 0, len: 5, reverse: false}, {name: right, start: 5, len: 5, reverse: true}] }`. `segments:` is a new optional strip sub-key, validated by bspgen and emitted by boardgen to apps only (the kernel does not need it: `board_config.h` is unchanged by it). Geometry is a board fact, as LED-RING-01 holds for `ring:`, so a bench correction is a YAML edit. Convention: pixel 0 of a segment (after `reverse`) is the end nearest the wheels. `max_ma: 100`: the bars share the 5 V boost with the motors and a sag during balancing costs a fall; a 5-pixel bar in one primary at full is about 85 mA (FastLED model).
2. **Rendering in bala's main task, no new task or thread.** The control thread never calls LED code. The LED code reads the snapshot the UI reads, through the existing short critical section. 10 SK6812 pixels are ~0.29 ms on the wire plus a 100 µs latch, waited on a semaphore (CPU yielded). The main task's wait becomes the time to the next LED frame, at most 40 ms (**25 fps**, `led_strip_set_fps(25)`); UI repaint, status-bar poll and telemetry keep their cadences. Justification: 10 ms period, 15 ms overrun threshold; a lower-priority task blocking < 0.5 ms per frame and taking the mutex only for a struct copy (priority inheritance) cannot push the loop past it. AC20 measures it.
3. **A pure mapping unit** (`apps/user/bala/bala_led.c/.h`): from `bala_led_in_t` (mode, fault, flags, tilt, trim, normalised references, arming progress, battery, remote state, theme colours, `now_ms`) to at most one render op per segment plus one marker op per segment (effect id, params, sub-segment). The glue (`bala_led_dev.c`) holds the strip, the 10-pixel `led_rgb16_t` frame and the effect state, and calls `led_fx_render` + `led_strip_show`.
4. **Mapping** (body = the whole segment; marker = the segment's last pixel, the top). Order = precedence:

   | # | Robot state (snapshot) | Body, both bars | Marker |
   |---|---|---|---|
   | 1 | `FAULT` (any `bala_fault_t`), or `failed`, or `gains_failed` | `LED_FX_STATUS` `ERROR` (red, 2 Hz) | none |
   | 2 | `FALLEN` | `LED_FX_STATUS` `WARN` (amber, 1 Hz) | none |
   | 3 | `wheel_busy` | `LED_FX_STATUS` `BUSY` (breathing) | ambient |
   | 4 | `CALIB` | `LED_FX_BREATHE`, theme accent | ambient |
   | 5 | `ARMING` | `LED_FX_LEVEL`, level = `arm_t / arm_s`, theme accent | ambient |
   | 6 | `RUN` and (\|ref_speed\| ≥ 0.05 or \|ref_turn\| ≥ 0.05): driving | per bar `LED_FX_LEVEL` of that wheel's share: left = clamp(ref_speed + ref_turn), right = clamp(ref_speed − ref_turn), magnitude 0..1; accent when ≥ 0 (forward), accent rotated 180° in OKLCh when < 0 (backward) | ambient |
   | 7 | `RUN`, otherwise: balancing | tilt gauge on both bars: `LED_FX_LEVEL`, green→amber→red palette along the bar, level = min(\|lean − trim\| / 10°, 1), peak marker in theme `fg` | ambient |
   | 8 | `IDLE`, motors enabled | `LED_FX_BREATHE`, accent, slow | ambient |
   | 9 | `IDLE`, motors disabled | `LED_FX_SOLID`, accent at 10 % | ambient |

   Ambient marker, first that applies: remote `LOST` (red, 2 Hz); low battery (amber, 1 Hz); remote `DRIVER` (steady accent); none → the marker pixel is part of the body. Low battery = `/tmp/battery` valid, `percent ≤ 25`, status `BATTERY_DISCHARGING`; missing/invalid is not low. Status colours (green, amber, red) are fixed across themes; neutral states take the system theme. `ref_turn`'s sign is `bala_cmd`'s, written in `bala_led.h`.
5. **Remote hook for BALA-02.** `bala_led_in_t.remote` is `BALA_LED_REMOTE_NONE | LISTENING | DRIVER | LOST`. LED-02 always passes `NONE`; BALA-02 fills it and reports `LOST` for 2000 ms after a lease expires. `LISTENING` lights nothing.
6. **Ownership.** bala opens the strip once at start (`led_strip_open()`, `O_WRONLY`) and holds it for the run; every `leave()` path closes it (the kernel's close sends the black frame); a crash or `kill` closes it at slot teardown. `EBUSY` → no lights, `leds: busy` shown once, retry every 2 s. `ENOENT` or `E2BIG` → no lights, no retry. LED-RING-01 does not interact (no `ring:` on the M5, no trigger).
7. **Boot blank.** `bala_safe` also opens and closes `/dev/ledstrip0` at boot when the board has one (Q11): after a warm reset or panic the SK6812s keep their last frame, and a "balancing" light on a robot that is not running is a wrong safety signal.
8. **Headless modes** (never enable the motors, like `probe`). `bala leds demo [--hold <ms>]` opens no I2C, walks the 9 body states and 3 markers with synthetic inputs, each for `--hold` (default 3000 ms), one line per state. `bala leds watch <s> [--off] [--gauge]` opens the hardware as the app does (base zero frame first), runs the real control thread with motors-enabled false (no code path in this mode can set it), renders from the live snapshot (`--off`: no strip; `--gauge`: tilt gauge whatever the mode, for checking by hand), prints a line on each state change and ends with a timing line.
9. **RAM.** bala defines `LED_STRIP_MAX_PIXELS 16` before including `led_strip.h`, and must not pay for effects it does not use: if `led_fx_render`'s dispatcher breaks the code budget, `sdk/led` gains a way to link only the effects an app names, with every existing caller's object byte-identical (Q15).
10. **Measurement image.** New profile `profiles/m5stack-core-led` = `m5stack-core-default` + `ledbench` and `leds` in `apps_flash`, `ci_elect: false` (as `m5stack-core-netram`): the bench M5 has no SD card and the daily image stays minimal.

### Ordering
- **BALA-02.** LED-02 may land first (BALA-02 waits on APP-DATA-01). LED-02 adds `ref_speed`, `ref_turn` (−1..1, references over `v_cmd_max`/`w_cmd_max`) and `arm_frac` to `bala_run_snap_t`, filled in `fill_snap` under the existing mutex, the `remote` input field, and `led=<name>` in `/tmp/bala.txt`. **BALA-02 adapts to LED-02**: it fills `remote`, reuses `ref_speed`/`ref_turn` for its "applied" JSON fields, appends its telemetry after `led=`, and adds the remote rows to `test_bala_led`. If BALA-02 lands first, LED-02 rebases and fills `remote` itself.
- **LED-RING-01.** No functional dependency. Both extend `LED_KEYS`/`validate_leds` and edit `led.md`, `adding-a-board.md`, `led-strip.md`: the second to merge resolves and keeps both sub-keys.

## Scope

- **Board**: the `leds:` entry of decision 1, each fact with a `# source:` comment ("to be confirmed on the bench" until AC21, then "bench <date>"); bspgen validation of `segments:` and its usage text; boardgen app macros for segments; capability tests updated so `ledstrip` is true for `m5stack-core`.
- **bala**: `bala_led.c/.h` (pure), `bala_led_dev.c` (glue), the snapshot fields, the main-loop pacing, the `leds` headless subcommand, the `led=` telemetry field, config keys `leds = 0|1` (default 1) and `led_brightness = 1..100` (percent, default 40); manifest `capabilities` gains `ledstrip` (not `requires`, so bala still builds for an IMU board without a strip), plus the sdk/led sources and `$ROOT/lib/ledstrip/ledstrip_core.c` if needed.
- **bala_safe**: the boot blank, its manifest (GPIO bit, `ledstrip` capability, not required).
- **ledbench**: only what AC18 needs on a 10-pixel plain-ESP32 strip; no behaviour change elsewhere.
- **Profile** `m5stack-core-led`.
- **Tests**: host suite `test_bala_led`, updates to `test_bala_log`, `test_bala_conf`, `test_bala_cli`, `test_bala_safe`; pytests for the declaration and segments, the safety rule and the isolation rule; board script `tests/board/led-m5.yaml`.
- **Docs**: `docs/dev/sdk/led.md` (segments, an M5Stack Core benchmark column, a bala example), `docs/user/bala.md` (what the bars mean), `docs/user/led-strip.md` (the M5Stack Core), `docs/dev/adding-a-board.md` (`segments:`), ADR 077 addendum (board-level segments, the plain ESP32 on the shared HAL, any driver fix), `project/roadmap/apps.md:36`, ROADMAP.md §6, `CHANGELOG.md`, `project/port-inventory.md` if `dbt port-inventory --check` asks.
- **Builder rules**: commit (or `git add`) before any test that reads the index; never `git commit --amend`. Scratch worktrees only under `/home/naej/repos/DuneOS.harness-wt/_tmp/wt/`, never `/tmp`; leave them in place and name them in the hand-back (an agent's `git worktree remove` is refused by the harness guard and stops the run). Board runs are the orchestrator's. No step enables the motors, drives GPIO25 or opens `/dev/dsp`. Never read or print a WiFi credential file or the NVS.

## Acceptance criteria

### Board declaration and generators
- [ ] AC1 — **Emission for the M5.** `tools/dbt/tests/test_bspgen_led_segments.py` regenerates `m5stack-core` into `tmp_path` (`regenerated_root`): `board_config.h` has `DUNEOS_LEDSTRIP_COUNT 1` and strip 0 `PIN 15`, `SIZE 10`, `CHIP 1` (sk6812), `ORDER 0` (grb), `MAX_BRIGHTNESS 255`, `MAX_MA 100`; `sdkconfig.board` has `CONFIG_DUNEOS_DRV_LEDSTRIP=y`; `_board.h` has `DUNEOS_LEDSTRIP_DEV "/dev/ledstrip0"`, segment count 2, and start/length/reverse for `left` and `right` matching `board.yaml`. The `hold_low_pins: [25]` output is unchanged. No test opens a gitignored path.
- [ ] AC2 — **`segments:` validation** (variants in `tmp_path`). Valid segments accepted. Refused, with a message naming the key: `segments:` on `type: gpio`; a name not `[a-z][a-z0-9_]*` or declared twice; non-integer `start`/`len`, `len < 1`, `start + len > size`; overlapping segments; non-boolean `reverse`; an unknown key; more than 8 segments. A strip without `segments:` is accepted and emits no segment macro.
- [ ] AC3 — **Pin conflicts on the M5.** Variants with the strip pin at 25 (`hold_low_pins`), 14 (display CS), 4, 18, 19, 23 (SD/SPI), 21 or 22 (I2C) are each refused. If bspgen does not refuse the `hold_low_pins` case today, it gains the check without changing any accepted board's output.
- [ ] AC4 — **Byte identity.** For every board except `m5stack-core`, the four bspgen outputs and `_board.h` are byte-identical to `origin/main`'s generators run from the git index (CardPuter and T-Embed included); the PR reports the diff. LED-01's `ledstrip` capability pytest now expects exactly the CardPuter, the T-Embed and the M5Stack Core.

### Mapping (pure, `tests/host/test_bala_led.c`, in `TESTS` before `all:` and in `.gitignore`)
- [ ] AC5 — **Known answers per state**, rendered through the real `sdk/led` into a 10-pixel frame over the declared segments:
  - (a) each row of decision 4 selects its effect and arguments; for every pair of rows whose conditions hold at once, the lower-numbered wins;
  - (b) `FAULT`: red at `now = 0`, dark at 250 ms, all 10 pixels; same for `failed`, `gains_failed` and each `bala_fault_t`;
  - (c) `FALLEN`: amber at 0, dark at 500 ms;
  - (d) balancing at 0°, 5°, ≥ 10° of |lean − trim| → 0 lit, 2 full + the 3rd at 50 % ±2 %, 5 full per bar; lowest pixel = palette green end, top = red end (OKLab distance ≤ 0.02); trim subtracted (lean 5°, trim 5° → 0);
  - (e) driving: speed +0.6, turn 0 → both bars 3 full in accent; speed −0.6 → same count in the backward colour, OKLCh hue 180° ±2° from the accent; speed 0, turn +0.4 → one bar forward and one backward, 2 full each, sides per the documented sign; |speed| and |turn| < 0.05 in RUN → the gauge;
  - (f) `ARMING` at `arm_frac` 0.5 → 2 full + the 3rd at 50 %;
  - (g) `IDLE` disarmed → steady accent at 10 % ±1 % of its linear level; enabled → luminance varies over one breathe period;
  - (h) markers: low battery (25 %, discharging) → amber on pixel `len−1` of each segment at 0 ms, dark at 500 ms, body untouched below; 25 % charging, 30 % discharging, missing battery → no marker; `LOST` > low battery > `DRIVER`; rows 1-2 show no marker;
  - (i) `reverse` honoured: the gauge fills from each segment's declared bottom.
- [ ] AC6 — **Themes, determinism, bounds.** Two themes with different `accent` → different idle frames, identical `FAULT`/`FALLEN` frames. Same inputs and `now_ms` → same frame. No op writes outside its segment (sentinels on both sides of a 10-pixel frame in a 14-pixel buffer stay untouched). The unit has no I/O, no allocation, no writable static (`nm` of the host object lists no `B b D d C`). `bala_led.h` offers no way to change the motors-enabled flag (grep, as `test_bala_cmd` does for `bala_cmd.h`).

### Integration in bala
- [ ] AC7 — **Isolation of the control loop** (pytest on the index): `bala_run.c` mentions none of `led_`, `ledstrip`, `bala_led`; `pthread_create` appears exactly once in `apps/user/bala/*.c`; `bala_led_dev.c` is called only from `bala.c` (main task) and the `leds` mode; the new snapshot fields are written only inside `fill_snap`'s locked section (review).
- [ ] AC8 — **Ownership and exit paths** (review + host tests of the glue over a pipe fd with `led_strip_attach`): one open at start, held until exit; every `leave()` path closes; `EBUSY` sets `leds: busy` once and retries every 2 s (fake clock); `ENOENT`/`E2BIG` disable lights without retry; `leds = 0` never opens; at most 25 frames/s (1 s of 1 ms ticks → 25 ±1 writes of 30 bytes); `led_brightness` 40 → `brightness16` at 40 % ±1 LSB.
- [ ] AC9 — **Main-loop cadence.** With the strip held, the wait is the time to the next LED frame, ≤ 40 ms; the UI repaint, `ui_statusbar_top_poll`, the `/tmp/battery` read (every 2 s) and telemetry (500 ms) keep their own cadences (host test of the scheduling helper, or review if inline).
- [ ] AC10 — **Telemetry and config.** `/tmp/bala.txt` gains `led=<name>` (`fault`, `fallen`, `wheel`, `calib`, `arming`, `drive`, `balance`, `ready`, `off`, padded to a fixed width); one fixed-width line, `test_bala_log` covers each name. `bala_conf` parses and writes `leds` and `led_brightness`; out-of-range rejected with the previous value kept; round-trip (`test_bala_conf`).
- [ ] AC11 — **Headless `leds` modes** (`test_bala_cli` over the fake hardware ops). `bala leds demo` prints `led state=<name> fx=<effect> marker=<none|battery|lost|driver> frame=<60 hex digits>` for the 9 body states and 3 markers in decision-4 order, each frame equal to AC5's known answer at its timestamp, with zero I2C calls. `bala leds watch <s>` writes the base zero frame first and last, never passes `motors_enabled = true` (the fake records every input), prints `led state=<name> fx=<effect>` on each change, ends with `leds watch frames=<n> dt_max_us=<n> overruns=<n> i2c_err=<n>`; `--off` opens no strip and reports `frames=0`. Bad arguments exit 2 with the usage line.
- [ ] AC12 — **Board-script safety rule.** `test_bala_board_scripts.py` accepts `bala leds demo …` and `bala leds watch …` and still refuses every other argument and every `enable`; its own tests cover the new forms. A pytest on the index finds none of `bala_run_set_enabled`, `motors_enabled = true`, `wheel_test` in the `leds` mode's source.
- [ ] AC13 — **Boot blank.** `bala_safe` opens and closes `/dev/ledstrip0` when `DUNEOS_LEDSTRIP_DEV` is defined, after zeroing the base, never before; a missing or busy node is ignored and logged at most once. `test_bala_safe` covers the order and the ignored errors. Its manifest gains the GPIO bit only; without a strip it builds and behaves as before.

### RAM (owner's top priority; figures in the PR and in `led.md`)
- [ ] AC14 — **App budgets** (`xtensa-esp32-elf-size -A` on bala's `app.elf` for `m5stack-core`, `origin/main` vs branch): `.text` + `.rodata` (+ `.literal`) grow ≤ 4096 B; `.data` + `.bss` ≤ 256 B; `heap_size` stays 32768. If the code budget fails with the full `led_fx_render`, apply Q15; if it still fails, stop and report the itemised figures. `bala_safe` grows ≤ 512 B of code.
- [ ] AC15 — **Kernel and runtime on the M5** (orchestrator, during AC18): internal `free` at idle (launcher up, bala not running) within 1024 B of `origin/main`'s image on the same board (baseline measured in the same session, or the M5 idle figure recorded in ROADMAP §6 for that commit, with its source); kernel heap taken by holding the strip (`bala leds watch 30` vs `--off`) ≤ 1024 B; after 20 open/close cycles (`ledbench frames 10`) `free` within 256 B; `dbt system size --profile m5stack-core-default` and `--profile m5stack-core-led` pass.

### Gates, board and docs
- [ ] AC16 — **Build gates.** `python3 tools/dbt.py flash kernel --build-only` with no new warning for `m5stack-core` (plain-ESP32 RMT path included); `kincony-A16`, `m5stack-cardputer`, `lilygo-t-embed-cc1101` still build; `dbt buildall` passes with bala, bala_safe, ledbench, leds built for the M5; `dbt port-inventory --check` passes; `tools/dbt/tests/test_ram02_static_ram.py` passes.
- [ ] AC17 — **Test gates.** `python3 tools/dbt.py test` passes; the new host suite is in `TESTS` before `all:` and in `.gitignore`; CI's pytest `FLOOR` rises by the new case count; tests enter through `dbt.cli.main` with `PYTHONPATH=tools`, never a subprocess of the CLI; tracked content read from the git index.
- [ ] AC18 — **Headless board script `tests/board/led-m5.yaml`** (orchestrator, `/dev/ttyUSB0`, profile `m5stack-core-led`, one session since each port open resets the M5, robot on its base; its header states the no-motor rule):
  - (a) `ls /dev` lists `ledstrip0`; `free`; `stop launcher`;
  - (b) `run ledbench frames 200` fps ≥ 200; `capped 120` 60 ±3; `cap` `est_ma ≤ max_ma`; `busy` `errno=EBUSY`; `rmt` exits 0; `math` prints every line of LED-01 AC26. The `math` lines and frame rates fill new M5Stack Core columns of `led.md`'s benchmark table, in cycles per pixel at the M5's configured CPU clock (read from its sdkconfig, stated in the table);
  - (c) `bala leds demo --hold 200` prints the 12 lines with frames equal to the host known answers;
  - (d) `bala leds watch 60 --off` then `bala leds watch 60`: both `overruns=0`, `i2c_err=0` (see AC20);
  - (e) `echo ready > /tmp/bala.txt`, `run -b bala`, sleep 20, `cat /tmp/bala.txt` shows `motors=off`, `led=` one of `calib`/`ready`/`off`, `overruns=00000`, `dt_max_us` ≤ 15000; while bala runs, `run ledbench busy` prints `ledstrip open errno=EBUSY` (if the exec pool cannot hold ledbench beside bala, the step records the error and the largest free extent, and the PR says so);
  - (f) `stop bala`, then `run ledbench busy` prints `ledstrip busy errno=EBUSY` (released); same after `run -b bala` then `kill bala`;
  - (g) `klog` shows `bala: motors 0` for each stop/kill, no `alloc failed`, no alert, no stack canary or end-of-stack watchpoint.
  The transcript goes in ROADMAP §6.
- [ ] AC19 — **LEG-37 boots.** Three cold boots of `m5stack-core-led` and one of `m5stack-core-default`: each shows the prompt, `bala_safe: base zeroed`, a clean `klog` (no RMT/ledstrip error) and `free`; the boot-stack peak stays within the M5's `main_task_stack` margin recorded by M5CORE-01; GPIO15 at reset does not change the boot mode.
- [ ] AC20 — **Control-loop jitter, with and without lights** (from AC18 d): `dt_max_us(on)` ≤ `dt_max_us(off)` + 1000 µs; both ≤ 15000; `overruns=0` on both; `frames` with lights on is 25 fps ±2 over the 60 s. The PR reports both lines and the control period. If the bound fails, stop and report (Q5's thread option is not taken without the orchestrator).
- [ ] AC21 — **Owner visual session** (wheels in the air, owner present, no sound, nothing enables the motors except (e)): (a) the `leds` test pattern: pin, count (10), order (pixels 0-3 red, green, blue, white); (b) `bala leds demo`: `left` is the robot's left bar, index 0 of each at the bottom, each state looks as its row says; (c) `bala leds watch 60 --gauge`: tilting by hand fills both bars from the bottom green→red, dark upright; (d) exit, `stop bala`, `kill bala` each leave the bars dark; after a reset during `watch`, dark once `bala_safe` ran; (e) optional, only if the owner runs a BALA-01 balance session anyway: the balancing gauge and the "driving" bars. Corrections go into `board.yaml` only, then AC1, AC18 (c) and the `# source:` comments are redone. Recorded in ROADMAP §6.
- [ ] AC22 — **Docs.** `docs/user/bala.md` "What the lights mean" table matching decision 4, plus `leds` and `led_brightness`; `docs/user/led-strip.md` names the M5Stack Core's bars; `docs/dev/sdk/led.md` segments from `board.yaml`, the M5Stack Core columns, a short "status bars from an app's state" example pointing at bala's pure unit; `docs/dev/adding-a-board.md` the `segments:` keys; ADR 077 addendum (segments are a board fact for apps, the kernel ignores them; the plain ESP32 on the shared HAL with its RMT figures; any driver change, Q16); `project/roadmap/apps.md:36`, ROADMAP.md §6 rows for AC18, AC19, AC21, `CHANGELOG.md` `Added`. `test_wiki_is_product_docs.py` passes.
- [ ] AC23 — **No sound, no credentials.** A pytest on the index: no file this spec adds or changes, outside `board.yaml`'s existing `hold_low_pins` line, names GPIO25 or `/dev/dsp`; no board step reads `/data/wifi*` or the NVS.

## Amendment A — code budget (orchestrator, 2026-12-20; supersedes AC14's code line, decision 8's placement and decision 4's backward colour)

Round 2 measured bala's code growth at 9912 B against 4096 B: about 3.5 KB from `sdk/led` (four effects) and about 4.1 KB from bala's own LED code, including about 1.4 KB for the headless modes and about 1.1 KB for the OKLCh rotation. bala's code is resident in the exec pool, which is RAM, on the board with the least of it. NET-RAM-03 is working to find WiFi room there at the same time. The budget is not raised to 10 KB. Instead:

- **A1 — Headless modes out of bala.**
  - `bala leds demo` and `bala leds watch` move to a separate test bin, `apps/user/bala_leds/`. It links the pure unit `bala_led.c` and the glue, plus, for `watch`, what it needs of bala's hardware and control path, so it never sits in bala's resident image.
  - The command forms become `bala_leds demo …` and `bala_leds watch …`. AC11, AC12, AC18 and AC21 follow the rename.
  - The safety pytest of AC12 covers `bala_leds`, with the same rules: no motors-enabled path, and the base zero frame first and last.
  - `bala_leds` goes in `profiles/m5stack-core-led` `apps_flash` only.
- **A2 — No OKLCh at run time.**
  - The backward colour of row 6 is computed once at start, when the theme is read, with the cheapest exact method that keeps AC5 (e)'s 180° ±2° hue check. If no such method fits, it comes from a fixed table per theme generated by dbt at build time.
  - No OKLab or OKLCh code is linked into bala; the PR shows it with `nm`.
- **A3 — Trim `sdk/led`'s share.**
  - bala links only what the four effects need. Tables and helpers the effects do not reach must not be linked (`nm` list in the PR).
  - Prefer the effects' 8-bit paths when they meet AC5's tolerances.
  - Existing callers stay byte-identical (the Q15 rule).
- **A4 — Budget.**
  - bala's `.text` + `.rodata` (+ `.literal`) growth must be at most **5120 B** over `origin/main`. `.data` + `.bss` stays at most 256 B.
  - `bala_leds` has no budget of its own beyond loading on the M5 with the launcher stopped.
  - If 5120 B is still missed, stop and report the itemised figures again, and do not raise the budget.
- Scope gains `apps/user/bala_leds/**`.
- **A5 — Round-3 status and rules (orchestrator).** Round 3 measured 6504 B against 5120 B, 1384 B over. Close that gap first: for example a cheaper sRGB-to-linear path (a 16-entry table or the 8-bit path instead of a full curve), a smaller mapping table, shared code between the rows, or `-Os` on the LED objects only. Re-measure the base (39719 B) from the scratch worktree `_tmp/wt/led02-base`.
- **A6 — `dependencies.lock`.** If a build rewrites `dependencies.lock`, leave it alone. Do not revert it with `git checkout` or `git restore`: the harness refuses any revert by an agent and stops the run. The orchestrator never commits that file.

## Out of scope
- The web remote (BALA-02): server, lease, page. LED-02 only provides the `remote` field, always `NONE`.
- The LED ring trigger (LED-RING-01), any kernel trigger on the M5.
- Changes to the controller, estimator, model, gains, tricks or command arbitration; changes to bala's existing UI screens except the `leds: busy` status text.
- Kernel changes: `/dev/ledstrip<N>`'s contract, the ABI, `symbols.c`, RGBW, a kernel boot-status LED policy, blanking on screen off.
- LED preferences outside `bala.conf`, a system-wide LED brightness.
- Other boards' LED declarations; the T-Embed frame-rate investigation (LED-RING-01 AC21).
- Hand-editing generated files.

## Risks
- **Unverified hardware.** Pin, count, order and sides come from M5GO-bottom reports, not this unit. A wrong pin shows nothing and harms nothing; a wrong order or side is a YAML edit. If the bars are driven by the base's MCU over I2C, or are RGBW, the design does not apply: stop and report (Q1).
- **Strapping pin.** GPIO15 (MTDO) is sampled at reset; an M-Bus accessory could pull it. AC19 checks three boots.
- **First plain-ESP32 run of the RMT HAL** (64-symbol blocks, threshold-interrupt refill, APB divider to 20 MHz). A defect means a fix under Q16, plus LEG-37 runs on the CardPuter and the T-Embed.
- **Code size.** bala's 35.3 KB already needs the launcher stopped; `led_fx_render` pulls every effect; without Q15 the growth may exceed 4 KiB and leave too little exec pool; ledbench may not load beside bala (AC18 e records it).
- **Power.** The bars share the IP5306 boost with the motors; 100 mA and 40 % are conservative; the FastLED model under-estimates real SK6812 draw.
- **Jitter.** The faster main-task wake-up (40 ms instead of 100 ms) adds snapshot copies under `r->mu`; priority inheritance bounds them, AC20 measures them. The RMT refill interrupt is a few µs per 32 symbols, about 4 per frame.
- **LEG-37.** The M5 kernel links new code (driver, HAL, ESP-IDF RMT); AC19 before merge.
- **Merge conflicts** with BALA-02 and LED-RING-01: "Ordering" says who adapts.
- **Stale light after a reset** is cleared only once `bala_safe` runs.

## Open questions (defaults taken)
- Q1 — Pin, count, order, chip: (a) GPIO15, 10, GRB, RGB SK6812; (b) other values found on the bench; (c) not on an ESP32 GPIO, or RGBW. Default (a), "to be confirmed"; (b) is a `board.yaml` edit after AC21 (a); (c) stops and reports.
- Q2 — Left/right split: (a) `segments:` in `board.yaml`, emitted to apps; (b) constants in bala. Default (a).
- Q3 — Layout: left 0-4, right 5-9 reversed, pixel 0 at the bottom, until AC21 (b) corrects it.
- Q4 — Current budget: 100 mA (default) vs 150 mA.
- Q5 — Rendering: bala's main task (default) vs a dedicated low-priority thread (only if AC20 fails, with the orchestrator's agreement).
- Q6 — Frame rate: 25 fps (default) vs 50 fps.
- Q7 — Tilt display: magnitude level from the bottom on both bars, green→red (default) vs a signed moving "bubble".
- Q8 — Gauge full scale: 10° of |lean − trim| (default) vs the 40° fall limit.
- Q9 — Low battery: ≤ 25 % and discharging (default; IP5306 25 % steps) vs a configurable threshold.
- Q10 — Remote states: an input enum filled by BALA-02, `LOST` for 2000 ms after a lease expires (default; LED-02 passes `NONE`).
- Q11 — Stale bars after a reset: `bala_safe` blanks at boot (default) vs documented and accepted.
- Q12 — `led_brightness = 40`, `leds = 1` in `bala.conf` (default) vs full brightness, no keys.
- Q13 — Headless mode names: `bala leds demo` / `bala leds watch` (default) vs flags under `probe`.
- Q14 — ledbench on the M5: a new `m5stack-core-led` profile, `ci_elect: false` (default) vs in `m5stack-core-default`.
- Q15 — If `led_fx_render` breaks AC14: `sdk/led` lets an app link only the effects it uses, existing callers' objects unchanged (default); bala reimplementing effects is refused.
- Q16 — A plain-ESP32 defect in the HAL or driver: fixed here with the ADR 077 addendum and LEG-37 runs on the CardPuter and T-Embed added to "Delivered when", if confined to `hal_ledstrip.c`/`drv_ledstrip.c` and the node's contract is kept (default); otherwise stop and report.
