Status: APPROVED (orchestrator, under the owner's autonomy mandate of 2026-12-19; drafted by factory-planner; Q16-Q17 and AC32(e) from owner exchanges of 2026-12-20)
Blocking questions: none
Priority: 3
Files scope: specs/SPEC-bala-01-balancing-app.md, apps/user/bala/**, apps/system/bala_safe/**, sdk/control/**, sdk/sensor/**, sdk/motor/**, sdk/ui/**, tools/dbt/capabilities.py, tools/dbt/boardgen.py, tools/duneos-bspgen.py, boards/m5stack-core/board.yaml, tests/host/**, tests/board/**, tools/dbt/tests/**, .github/workflows/ci.yml, profiles/m5stack-core-default/**, docs/dev/**, docs/user/**, mkdocs.yml, ROADMAP.md, CHANGELOG.md, kernel/duneos_kernel/src/drivers/drv_klog.c, kernel/duneos_kernel/src/klog*.c, kernel/duneos_kernel/include/duneos/klog.h, docs/adr/047-*.md, .knowledge/**
Depends on: M5CORE-01
Delivered when: the verifier approves, and the motors-off headless board run AC31 passes on the M5Stack Core. The owner sessions AC32-AC37 (motors on, owner at the bench) may be pending at merge and are recorded in ROADMAP §6 "Pending board runs"; BALA-01 is ticked `[x]` only once they pass.
Verified: factory-run-20261220-051436

# SPEC — BALA-01: `bala`, a self-balancing app for the M5Stack Core on the M5Bala base, built on reusable SDK pieces

## Context

- **Owner need.** The robot balances, drives forward and back, and turns. Its balance tilt can be adjusted. It does tricks, at least a 180° turn to the right.
  - It must do better than M5Stack's example (`m5stack/M5Bala`, `src/M5Bala.cpp`). That example:
    - runs a PID on the MPU6050 angle at 100 Hz, with no gyro calibration;
    - treats the wheel counter as a speed;
    - has fixed gains;
    - turns by offsetting one wheel;
    - has no link-loss stop.
  - Remote control over WiFi is BALA-02. This spec provides the command path a remote will feed: speed, turn and trick requests.
- **Owner rules.**
  1. When the SDK lacks something, the SDK is extended; the app keeps only what is specific to bala.
  2. Every control and estimation block lives in one documented, pure SDK piece other apps can reuse: PID, Kalman, complementary filter, ramps, low-pass, dead-zone compensation, state feedback, LQR.
  3. The UI uses `sdk/ui` and its themes. A reference that drew raw gfx colours was rejected.
- **M5CORE-01 (merged before this) provides** the `m5stack-core` board and profile, the IP5306 battery backend, and an `imu:` board key: `type`, `i2c_id`, `addr`, a marker capability `imu` with no sources, and a boardgen `_imu_block` emitting `DUNEOS_IMU_DRIVER`/`_I2C_DEV`/`_ADDR`.
  - This spec **extends** that key and capability. It adds the `axes` mapping, the capability's `sources` (generic file + `lib{driver}.c`) and the axis-map macros.
  - It does not re-create them. Read the merged code first.
- **Measured on the board, 2026-12-19.**
  - **Base (I2C 0x56).**
    - Motor command: write register 0x00 + int16 LE m0, m1 (PWM, ±255).
    - Counts: write 0x04, then read 4 bytes. These are two int16 LE counts since the last read, cleared on read. They are not a speed: about 1500 counts/s at PWM 60.
    - The base ignores the register pointer otherwise: every read returns the same 4 bytes, then 0xFF. No battery.
    - The same PWM sign on both motors gives the same direction of travel. The counters are mirrored: PWM +60 on both gives e0 < 0 and e1 > 0.
    - The physical direction PWM+ drives is unknown.
    - The base keeps its last command when nobody talks to it, even across an ESP32 reset.
  - **IMU.** MPU9250 at 0x68, WHO_AM_I 0x71.
    - Upright: +1 g on chip Z.
    - Leaning toward the screen drives Y negative (≈ −0.26 g at ~15°).
    - The axle is gyro X, positive when the robot tips backwards.
    - Held "upright" by hand, Y read +0.07..+0.10 g: the balance point is a few degrees off.
    - The yaw sign has not been measured.
  - **Serial.** Opening the CP2104 port resets the board, so a board script runs as one session.
  - **Display.** Scale-2 gfx text costs one SPI transfer per glyph row. A full refresh took about 2.4 s in the reference.
- **Platform facts** (origin/main 0b4f7571).
  - **Timing:** tick 1 kHz; `clock_nanosleep(TIMER_ABSTIME)` exported.
  - **Threads:**
    - `pthread_create` is allowed when `heap_size > 0`, and `pthread_attr_setstacksize` exists;
    - no priority attribute is honoured;
    - app main tasks run at priority 2.
  - **libc and helpers:**
    - `atan2f`/`sqrtf`/`sinf`/`cosf`/`expf`/`fabsf`/`lrintf`/`strtof` are in `tools/dbt/libc_pure.yaml`;
    - `sdk/i2c/smbus.h` has the block read/write;
    - `duneos_data_path()` gives `/data/<app>/`.
  - **Build and manifest:**
    - `manifest.py` limits `category`;
    - `test_app_icon_glyphs.py` wants a distinct MDI glyph per app;
    - `test_select_error_no_spin.py` refuses a raw `select(...) <= 0`;
    - `test_gates_cover.py` ties the ROADMAP LEG-17 "N suites" count to the Makefile.
- **How an app is stopped (read from the code).**
  - `stop`, `kill` by name and Ctrl-C are requests, delivered on the app's main task at a safe point (the `select`/`poll`/sleep/`clock_nanosleep`/cond/sem/`pthread_join`/`read` wrappers; ADR 060).
  - A SIGTERM/SIGINT handler runs there (ADR 064), and the waiting call returns `EINTR`.
  - The app is forced out `DUNEOS_STOP_GRACE_MS` = 1000 ms after the request. Pthreads get no stop: they are deleted at app exit wherever they are, possibly mid I2C transfer.
  - Crash, stack overflow and app WDT exit at once. SIGKILL exits at the next safe point with no handler. There is no `atexit`.
  - **Consequence.** On stop, kill or Ctrl-C the app can always zero the motors: handler, then join the control thread, then write zero, well within 1000 ms.
    - It cannot on crash, SIGKILL, a forced stop, a panic or a reset.
    - On a reset, only something that runs at boot can stop wheels the base is still driving.
- **Reference implementation** (local branch `board/m5stack-core`, worktree /home/naej/repos/DuneOS.harness-wt/m5core, commits c3b1fbcf, e639395d, f7f7478c). It is a starting point, not the deliverable.
  - Kept as ideas:
    - complementary filter, and state feedback on tilt/rate/position/speed;
    - yaw-rate PI, heading-based turns, learned trim;
    - arming when upright, fall cut-off, dt fault.
  - Defects this spec corrects:
    - gains guessed, with no model and no stability proof;
    - arming on tilt alone;
    - a turn can eat the balance authority at saturation;
    - a discontinuous dead-zone map;
    - the trim in RAM only, not paused at saturation;
    - no lifted or runaway detection;
    - motors enabled by a config file;
    - no stop handler;
    - nothing zeroes the base at boot;
    - I2C, IMU and base code inside the app;
    - raw `GFX_RGB` colours;
    - unbounded telemetry;
    - no plant model in the tests.

## Scope

1. **`sdk/control/`**, one pure-C library, header `sdk/control/include/duneos/control.h`.
   - Rules: float only, no allocation, no writable statics, no I/O; the caller owns the state.
   - Blocks:
     - first-order low-pass;
     - slew/rate limiter and ramp;
     - PID: output limits, filtered derivative on measurement, conditional-integration anti-windup;
     - clamped PI;
     - complementary filter;
     - 2-state Kalman (angle + gyro bias), with a measurement that can be gated or inflated;
     - continuous dead-zone compensation;
     - saturation helpers;
     - state-feedback `u = −K·(x − x_ref)`, n ≤ 6;
     - discrete LQR solver (Riccati iteration, n ≤ 6, m = 1), usable on host and device.
   - Apps link it through `sources:`.
2. **IMU in `sdk/sensor/`.**
   - A generic `<duneos/imu.h>`.
   - A backend for the InvenSense MPU6050/6500/9250 register map:
     - init with range and DLPF;
     - burst read in documented SI units;
     - a gyro-bias calibration that refuses a moving sensor;
     - a chip-to-board axis map read from `board.yaml` (`imu.axes`).
   - The M5CORE-01 `imu` capability gains these sources, and boardgen emits the axis-map macros.
3. **M5Bala base in `sdk/motor/`** (`<duneos/m5bala.h>`, over `smbus.h`):
   - motor write (clamped to ±255);
   - counts read;
   - the plausibility rule (a 0xFF-filled or out-of-range reply is an error);
   - `m5bala_stop()`, zero with retries.
   - No `board.yaml` key: the base is an accessory.
4. **`sdk/ui` widgets**, drawn only in `ui_theme()` colours, each with a pure, host-tested geometry part:
   - a value row (label/value/unit) redrawn alone;
   - a centred signed bar;
   - a tilt indicator.
5. **`apps/user/bala/`**, bala-specific only:
   - the robot frame and its sign configuration;
   - the plant model table and the gain derivation;
   - the state machine (CALIB, IDLE, ARMING, RUN, FALLEN, FAULT; motors-enabled is a separate flag);
   - trim, tricks, command arbitration for BALA-02;
   - the 100 Hz control thread;
   - screens and menus, config, telemetry, a fault recorder;
   - a headless `probe` mode that never drives.
   - Pure logic lives in host-compiled files.
6. **`apps/system/bala_safe/`**: a one-shot boot service. If a base answers at 0x56, it writes zero, logs one line and exits.
7. **Profile `m5stack-core-default`**: add `bala` and `bala_safe` (Q14).
8. **Tests**: host suites per SDK block and per bala module, including a closed-loop plant simulation; pytest for the capability, boardgen, manifest and safety rules; one motors-off board script.
9. **Docs**:
   - `docs/dev/sdk/` pages for control, IMU and motor, plus the UI additions;
   - `adding-a-board.md` (`imu.axes`) and `docs/dev/sdk/app-manifest.md`;
   - `docs/user/bala.md` with a `mkdocs.yml` nav entry;
   - ROADMAP (row and §6) and CHANGELOG.
10. **Builder rules**:
    - never `git commit --amend`;
    - commit or `git add` before any test that reads the git index;
    - run `git submodule update --init` if needed;
    - `docs/` is product docs;
    - no sound;
    - no automated step ever enables the motors, and you never run a motor-on command on the board yourself;
    - never hand-edit a generated file.

## Acceptance criteria

### SDK — control
- [ ] AC1 — **Header and purity.**
  - `control.h` declares every Scope 1 block, each with units, its state struct and a reset function.
  - `tools/dbt/tests/test_sdk_control.py` checks that `sdk/control/*.c`:
    - has no `malloc`/`calloc`/`realloc`/`free`;
    - has no non-const file-scope `static`;
    - includes none of `fcntl.h`, `unistd.h`, `stdio.h`, `duneos/gfx.h`;
    - defines every declared function.
- [ ] AC2 — **Known answers.** `make -C tests/host test_control && tests/host/test_control` exits 0. The suite compiles the shipped sources and every expected value is derived in a comment:
  - **Low-pass:** a step gives `1 − (1−α)^n` within 1e-5.
  - **Slew:** the target is reached in exactly `ceil(Δ/(rate·dt))` steps, with no overshoot.
  - **PID:**
    - the P, I and D terms each match hand values within 1e-4;
    - no derivative kick on a setpoint step;
    - anti-windup: the integrator does not grow over 100 saturated steps, and the output leaves the limit within 2 steps after the error reverses.
  - **Complementary filter:** unit DC gain from the accelerometer, and it follows a gyro ramp.
  - **Kalman** (constant angle, 2 °/s bias, seeded noise, 100 Hz):
    - the bias is within 0.1 °/s after 10 s;
    - the angle error is below 0.2° RMS over the last 5 s;
    - with the measurement gated off, it integrates the bias-corrected gyro.
  - **Dead-zone compensation:** continuous (documented Lipschitz L), odd, monotone, `f(0) = 0`, `f(±1) = ±1`.
  - **State feedback:** n = 4 dot product.
  - **LQR:**
    - the scalar case matches the closed-form DARE within 1e-4;
    - on a discrete double integrator, the closed-loop spectral radius is < 1 (Jury test in the test).
- [ ] AC3 — **Estimator choice (Q1).** `test_bala_sim` runs the closed loop with each estimator. Both stay up. The Kalman tilt RMS error is ≤ the complementary filter's over the push and trim-error scenarios. Both values are printed.

### SDK — IMU
- [ ] AC4 — **IMU sources and capability.**
  - `<duneos/imu.h>` and the MPU backend are in `sdk/sensor/`.
  - The `imu` capability resolves to the generic file plus `lib{driver}.c`.
  - A `tools/dbt/tests` test checks this against a `board.yaml` in `tmp_path`, and checks that a board without `imu:` lacks the capability.
- [ ] AC5 — **Axis-map macros.**
  - boardgen emits the axis map (index and sign per board axis) only for a board declaring `imu.axes`.
  - It refuses a map that is not a signed permutation of x/y/z, naming the field.
  - Every other board's `board.h` and bspgen outputs are byte-identical before and after, regenerated into `tmp_path` by a test.
- [ ] AC6 — **MPU backend.** `test_imu_mpu` exits 0, running the shipped backend over a stubbed I2C:
  - **Init:** writes the documented registers. WHO_AM_I 0x71/0x73/0x70/0x68 is accepted; any other value gives `-ENODEV`.
  - **Burst read:** a 14 B big-endian burst decodes to the expected SI values.
  - **Axis map:** all 48 signed permutations match a reference table.
  - **Bias calibration:** gives the mean of a still series, and `-EAGAIN` above the documented peak-to-peak.
  - **I2C error:** gives `-errno`, with the output untouched.
- [ ] AC7 — **Board entry.**
  - `boards/m5stack-core/board.yaml` gains `imu.axes`: identity until AC32 (d) measures it (Q4).
  - bspgen on it succeeds; a test runs it into a temporary copy.

### SDK — motor base
- [ ] AC8 — **Base protocol.** `test_m5bala` exits 0, running the shipped source over a stubbed I2C:
  - **Write:** exactly `00 m0lo m0hi m1lo m1hi` to 0x56, clamped to ±255.
  - **Read:** sends `04`, then reads 4 B decoded as two int16 LE.
  - **Implausible reply:** all-0xFF, or a count over the per-read bound, gives `-EIO`.
  - **`m5bala_stop()`:** retries up to 3 times; it returns 0 at the first success, else the last `-errno`.
- [ ] AC9 — **SDK docs.**
  - `docs/dev/sdk/` has pages for control, IMU and motor (API, units, an example).
  - The UI page lists the new widgets.
  - `app-manifest.md` and `adding-a-board.md` cover the `imu` capability and `imu.axes`.
  - `mkdocs.yml` lists the new pages.

### SDK — UI widgets
- [ ] AC10 — **Widget geometry.** `test_ui_gauge` exits 0 and checks:
  - the extents for −max, −max/2, 0, +max/2, +max and out-of-range values (clamped);
  - the tilt indicator end points at 0°, ±15° and ±90°;
  - that no geometry function writes outside its rectangle.
- [ ] AC11 — **Theme colours only.** A `tools/dbt/tests` check finds no `GFX_RGB(`, `GFX_WHITE`, `GFX_BLACK` or 0x-literal colour in the new `sdk/ui` sources or in `apps/user/bala/*.c`.

### App logic (host-tested)
- [ ] AC12 — **Robot frame mapping** (keys `fwd`, `up`, `gyro_sign`, `yaw_sign`, `motor_sign`, `swap`). `test_bala_ctrl`, with the measured defaults:
  - (ay, az) = (−0.26 g, 0.966 g) gives +15° ± 0.5°, and (+0.26, 0.966) gives −15°;
  - a positive gyro X gives a negative tilt rate;
  - PWM +60 with (e0, e1) = (−n, +n) reads as both wheels forward when `motor_sign = +1`, and flipping `motor_sign` flips both;
  - a clockwise yaw seen from above reads as positive "turning right" with the default `yaw_sign`.
- [ ] AC13 — **Safety logic** (`test_bala_ctrl`; output 0 on both wheels where stated):
  - (a) Motors disabled (the default): no input gives a non-zero output.
  - (b) Arming needs, all held for `arm_s` = 1.0 s:
    - motors enabled;
    - |lean| < 3°;
    - |rate| < 10 °/s;
    - |wheel speed| under the documented bound.

    Any violation inside the window refuses.
  - (c) The output ramps from 0 and reaches the command no sooner than 0.25 s.
  - (d) |lean| > 40° → FALLEN, output 0. Re-arming needs (b) again.
  - (e) dt ≤ 0 or dt > 2.5 periods → FAULT, output 0. Only a reset leaves FAULT.
  - (f) 3 consecutive I2C failures → FAULT. After 1 or 2, no new output is computed and the loop resumes.
  - (g) Runaway: |wheel speed| > 90% of the model maximum, or a saturated output, for 0.5 s → FAULT. This covers a robot lifted while balancing.
  - (h) Disabling the motors in any mode → output 0 in the same step.
- [ ] AC14 — **Command arbitration** (`test_bala_cmd`).
  - Posts are `{source, speed −1..1, turn −1..1, timestamp}`, plus trick requests, from at least the local and remote sources.
  - A source silent for longer than `cmd_timeout` (300 ms):
    - contributes 0 speed and 0 turn;
    - aborts the trick it started, holding the current heading.
  - No function of the module can change the motors-enabled flag; a test greps its header.
  - Inputs are clamped, and go through the `sdk/control` slew limiter.
- [ ] AC15 — **Tricks.**
  - The set: turn right/left 90°, right/left 180°, spin 360° right, step forward/back by a documented distance.
  - A trick is accepted only in RUN with |lean| < 5°, |speed| < 20% of max and no trick running; otherwise it is refused with a reason code.
  - A turn follows a trapezoidal yaw-rate profile, closed on the integrated heading.
  - A manual turn, a fall, a fault, disabling the motors or a stale source aborts the trick.
- [ ] AC16 — **Headroom and trim.**
  - |u_balance| + |w| ≤ 1, and the balance term is never clipped: with u_balance = 0.9 and a large turn, |w| ≤ 0.1.
  - Integrators do not change while the output is saturated.
  - Learned trim:
    - changes by at most 0.2 °/s;
    - is frozen while a command is non-zero, a trick runs, |lean| > 5° or the output is saturated;
    - is clamped to ±10°.
  - The user trim step is 0.1°. The effective balance point is the user trim plus the learned trim.
- [ ] AC17 — **Plant simulation.** `test_bala_sim` exits 0.
  - **The model**, integrated at ≥ 1 kHz:
    - a wheeled inverted pendulum (body and wheel dynamics);
    - a DC motor with back-EMF, PWM as voltage;
    - the dead zone and ±255 saturation;
    - seeded accel and gyro noise, a constant gyro bias, the DLPF lag;
    - counts-since-last-read quantisation and one period of delay.
  - **The controller** is the shipped one (the app's pure files plus `sdk/control`), run at 100 Hz with the shipped defaults.
  - **Scenarios:**
    - S1: from leans of ±5° and +10°, it stays in RUN for 30 s, with |lean| < 1° from 3 s and |pos| < 0.2 m.
    - S2: S1 holds at each corner of mass, CoM height and motor gain ±30%, and dead zone ±50%. Exception decided 2026-12-20: at the two dead-zone extreme corners (×0.5 and ×1.5) the lean bound is 2° instead of 1°; the PR reports the measured worst value at those corners.
    - S3: after a 0.3 m/s kick, |lean| < 1° within 3 s.
    - S4: with the balance point 4° off the trim, it stays up 60 s and the learned trim converges within 0.5°.
    - S5: a speed command of 0.5 is reached within 10% after 3 s, and returning to 0 stops within 0.15 m.
    - S6: the 180° right turn ends at 180° ± 5° within 4 s, with |lean| < 5° and no fall.
    - S7: from a 45° start it never arms.
    - S8: wheels off the ground during RUN → FAULT within 1 s.
    - S9: a 3-period sensor dropout → FAULT, output 0.
- [ ] AC18 — **Gains derived.**
  - Every model parameter sits in one table with a `measured <date> <how>` or `assumed <reason>` comment.
  - The default gains are the `sdk/control` LQR result for that table, with the one-period delay in the model and Q/R written next to them.
  - `test_bala_sim` re-derives them and matches the shipped values within 1%.
  - Internal units are SI. The output is normalised to −1..1 before dead-zone compensation and PWM scaling.
- [ ] AC19 — **Config.** `/data/bala/bala.conf` (through `duneos_data_path`) is parsed by a pure, host-tested parser (`test_bala_conf`):
  - unknown keys are ignored;
  - an out-of-range value is rejected and its default kept;
  - no key enables the motors: `motors = 1` has no effect;
  - writing then parsing round-trips exactly.

  Saving is refused while ARMING or RUN (Q9). If `sscanf`/`strtok` are neither exported nor allowed as pure libc, parse with what is.
- [ ] AC20 — **Headless never drives** (`test_bala_cli`). `bala probe [--watch <s>] [--timing <n>]` runs over a stubbed hardware layer.
  - On every path, every motor write is the zero frame, and at least one is written before returning.
  - It prints `imu: who=0x.. ok|missing` and `base: ok|missing`.
  - `--watch` prints one line per 100 ms: board-frame accel/gyro, tilt, cumulative e0/e1, heading.
  - `--timing` prints `cycle_us mean=<n> max=<n>`.

### App runtime and UI
- [ ] AC21 — **Manifest and build.**
  - `duneos.yaml`:
    - category `tools` and `icon: bala`, with a distinct MDI glyph in `icon.svg`;
    - `heap_size > 0`;
    - permissions exactly GPIO|SPI|I2C|FS_READ|FS_WRITE|INPUT|FB;
    - `capabilities: [display, imu]` and `requires: {imu: true}`;
    - sources for `sdk/control`, the IMU, `sdk/motor`, `sdk/ui` (themes, statusbar, action menu, the new widgets) and `sdk/input`.
  - `dbt build` for m5stack-core passes with no warning and no unresolved symbol.
  - `test_app_icon_glyphs.py` passes.
- [ ] AC22 — **Control thread.**
  - One pthread with an explicit stack size, paced by `clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME)` at `rate` Hz (default 100, range 50..200).
  - It carries the app's only I2C traffic.
  - It makes no display, file or `snprintf` call: a test greps its source for `gfx_`, `ui_`, `open(`, `write(`, `printf`.
  - The UI reads a snapshot under a mutex held only for a struct copy.
- [ ] AC23 — **Every exit path zeroes the motors.**
  - SIGTERM and SIGINT handlers only set a flag.
  - The main loop waits through `duneos_input_select`, then joins the control thread.
  - The control thread's last I2C act is `m5bala_stop()`, and the main task calls it again before `duneos_exit`.
  - The same applies to: BACK-to-exit, a missing IMU or base (zero first, then the message), calibration failure, `pthread_create` failure.
  - One klog line `bala: motors 0 (<reason>)` per path; reasons are exit, stop, fall, fault, disable, start.
  - The zero frame is the first write once `/dev/i2c-0` is open.
- [ ] AC24 — **Motors are enabled only by a person at the device.**
  - Every launch starts with the motors disabled.
  - Enabling takes the MENU "Enable motors", then a VALIDATE confirmation on a second screen.
  - The enabled state is never persisted, and headless mode cannot enable.
  - The status line always shows the disabled state.
- [ ] AC25 — **UI.**
  - `ui_create` with the system theme, `ui_statusbar_top(ui, "Bala")` polled at idle.
  - Main screen, drawn with the AC10 widgets in theme colours: mode, tilt indicator, effective trim, heading, both outputs as centred bars, overruns, I2C errors.
  - Redraws touch only changed fields through `ui_flush_rect`, at most 5 Hz, in scale-1 text.
  - Action menu (`ui_action_menu`):
    - Enable/Disable motors;
    - Trim ±0.1°;
    - Learn trim on/off;
    - Save settings;
    - the AC15 tricks;
    - Wheel test (needs motors enabled plus its own confirmation);
    - Exit.
  - Buttons:
    - PREV/NEXT adjust the trim by 0.1° while balancing, and move the selection in menus;
    - VALIDATE confirms;
    - BACK disables the motors if they are on, else exits.
  - The intent-to-action map is a pure function tested in `test_bala_ctrl`.
- [ ] AC26 — **Telemetry.**
  - `/tmp/bala.txt` is one fixed-width line, rewritten at most at 2 Hz: `mode`, `motors on|off`, `tilt`, `trim`, `heading`, `pos_m`, `vel`, `out_l`, `out_r`, `dt_max_us`, `overruns`, `i2c_err`, `calib`.
  - After a FALLEN or FAULT, once the motors are at zero, the last ≥ 2 s of samples are written once to `/sd/bala/fault-<n>.csv` if `/sd` is mounted. The format is host-tested.
  - Fixed memory, ≤ 8 KiB.
- [ ] AC27 — **`bala_safe`.**
  - Permissions I2C only, no display, no heap pool.
  - With no device at 0x56: it exits 0 after one probe and writes nothing else.
  - With a base present: `m5bala_stop`, then the log line `bala_safe: base zeroed`.
  - Its pure part is host-tested.
- [ ] AC28 — **Profile.**
  - `apps_flash` lists `bala` and `bala_safe`.
  - `init_flash` gets `{ path: /bin/bala_safe.dap, restart: "no" }`, placed before the launcher.
  - `system check` and `system size` pass for `m5stack-core-default`.
- [ ] AC29 — **Automation never enables the motors.** A `tools/dbt/tests` test scans `tests/board/**`. It fails on any step that runs `bala` with anything but no argument, `probe ...`, or a stop or kill of it, and on any `enable` next to `bala`. The rule is stated at the top of the board script.

### Gates
- [ ] AC30 — **After committing:**
  - `python3 tools/dbt.py test` passes.
  - `make -C tests/host test` builds every new suite with `-Werror`.
  - The ROADMAP LEG-17 suite count matches the Makefile.
  - The CI `FLOOR` is raised by the new pytest count, with a comment.
  - `dbt buildall` on m5stack-core passes with no new warning.
  - `git diff --quiet origin/main...HEAD -- kernel/ arch/ lib/ libdune/ platform/ ':!kernel/duneos_kernel/src/drivers/drv_klog.c' ':!kernel/duneos_kernel/src/klog_ring.c' ':!kernel/duneos_kernel/include/duneos/klog.h'` holds: no kernel or ABI change beyond the `/dev/klog` write of Q11.
  - `flash kernel --build-only` for m5stack-core passes.

### Board, headless, motors off
- [ ] AC31 — **Headless run on the M5Stack Core, motors never enabled.**
  - `tests/board/bala-headless.yaml` runs in one `dbt shell script` session, the robot on its base. The transcript goes in ROADMAP §6.
  - Steps:
    - H1: `bala probe` prints `imu: who=0x71 ok` and `base: ok`.
    - H2: `bala probe --timing 1000` shows `max` ≤ 5000 µs.
    - H3: `stop launcher`, `run -b bala`, wait 60 s. `/tmp/bala.txt` shows `motors off`, `overruns 0`, `dt_max_us` ≤ 15000 and `i2c_err 0`.
    - H4: `stop bala` → klog shows `'bala' stopped at a safe point after` and `bala: motors 0 (stop)`.
    - H5: relaunch, then `kill` it → the same two lines.
    - H6: `start launcher`. `free` is within 1 KiB of its value before H3, and `ps` shows only the resident services.
    - H7: 3 boots → each klog shows `bala_safe: base zeroed`.
    - H8: no klog alerts.

### Board, owner sessions (owner at the bench; may be pending at merge)
- [ ] AC32 — **O0, motors off, `bala probe --watch`.**
  - (a) Roll the robot one wheel turn towards the screen: counts per revolution, and the e0/e1 forward signs (gives `motor_sign`).
  - (b) Turn the left wheel only: which channel is left (`swap`).
  - (c) Rotate the robot clockwise seen from above: the gyro Z sign (`yaw_sign`).
  - (d) Lay the Core screen-up: the chip axis that reads +1 g (gives `imu.axes`).
  - (e) No scale and no special tool needed:
    - **Wheel radius:** roll the robot over a known length (an A4 sheet edge is 297 mm). The cumulative counts give counts per metre, and so the radius once (a) gives counts per revolution.
    - **Pendulum length and inertia:** identified from the IMU, motors off, with `bala probe --watch` logging. Hang the robot by its axle and let it swing: the period, from the gyro, gives the pendulum length. Or hold it near upright and let it fall onto a cushion: the exponential growth rate of θ gives sqrt(g/l_eff).
    - **Mass:** optional, recorded `assumed` from M5Stack's published weights. The model and the ±30% box of AC17 S2 must not depend on it more than that.
    - A host-tested helper in `apps/user/bala/` turns a logged swing or fall into the model values, with the formula and a known-answer test.
  - The results update the table with `measured` provenance, and AC18 is re-run green.
- [ ] AC33 — **O1, wheels in the air.**
  - Enable through the UI.
  - The Wheel test confirms PWM+ drives forward, and records the dead zone and the counts/s at three PWM levels.
  - BACK, `stop bala` and a tilt past 40° each stop the wheels within 100 ms and log `bala: motors 0 (...)`.
- [ ] AC34 — **O2, balance.**
  - It arms when held upright and still.
  - It stays up hands-off for 60 s, with |pos_m| < 0.5 m and no FAULT.
  - It recovers a light push.
  - Lifted: FAULT, wheels stopped within 1 s.
  - Laid down past 40°: motors off.
- [ ] AC35 — **O3, motion and tricks.**
  - Step forward and step back each move and stop.
  - "Turn right 180°" ends at 180° ± 10° and stays up; "Turn left 90°" likewise.
  - A trick asked while not balancing is refused on screen.
- [ ] AC36 — **O4, trim.**
  - Trim ±0.1° updates live.
  - Learn trim reduces the drift seen in O2.
  - Save is refused while balancing, accepted after disabling, and persists across a relaunch and a reboot.
- [ ] AC37 — **O5, reset with the wheels running.** In the air, with a non-zero command, press reset. The wheels stop before the launcher appears (`bala_safe: base zeroed`). Record the time from reset to stop.
- [ ] AC38 — **Docs and records.**
  - `docs/user/bala.md` covers:
    - what the app does;
    - arming and enabling;
    - buttons and menu;
    - trim and tricks;
    - stop behaviour;
    - the residual case: after a crash or a forced stop the wheels keep their last command until the robot is lifted, BACK is pressed in a new run, or the board is reset.
  - The AC9 pages exist.
  - The ROADMAP row BALA-01 stays `[~]` until AC32-AC37 pass, with its §6 entries.
  - CHANGELOG is updated, and `test_wiki_is_product_docs.py` passes.

## Out of scope

- BALA-02: the WiFi remote and any network listener, remote motor enable.
- Battery, display or board changes other than `imu.axes`.
- Reflashing the base's firmware.
- The kernel, HAL, `lib/`, libdune and the ABI, except the `/dev/klog` write of Q11.
- Existing `sdk/sensor` backends and existing `sdk/ui` behaviour: additions only.
- Generated files, other boards, sound.
- Battery-voltage gain scheduling and the magnetometer.

## Risks

- **Motors left running.** A crash, SIGKILL, a forced stop, a panic, or the ESP32 losing power without the base leave the wheels at their last command.
  - AC23, `bala_safe` (AC27, AC37) and the docs (AC38) cover what they can.
  - A full fix needs a kernel exit hook (Q2).
- **Thread deleted mid-transfer.** A forced stop could leave the I2C bus lock held. Handler plus join makes that the exception. H4 shows which case happened.
- **Flash stalls.** On the ESP32 a LittleFS write suspends the cache on both cores. That is why saves are refused while armed; the dt fault catches the rest.
- **Timing.**
  - The control pthread's priority is ESP-IDF's default and is not verified above 2. H3 measures it.
  - The display must never sit on the control path.
  - I2C at 100 kHz costs about 3 ms per cycle (estimate).
- **Wrong signs make a positive-feedback loop.** O0 settles them without motors. The fall cut-off, the runaway FAULT and the two-step enable bound the damage.
- **Model parameters are assumed until O0/O1.** The ±30% box is the margin; the gains are re-derived after the measurements.
- **Memory.** No PSRAM, so every buffer is fixed.
- **IMU variants.** Other Cores ship an MPU6886 or an SH200Q; those get `-ENODEV`.
- **LEG-37.** The `/dev/klog` write of Q11 changes what every board links, so Q11's LEG-37 boot run (3 cold boots, `free`, `klog` clean) on each connected board is required before merge; everything else leaves other boards' outputs byte-identical.

## Decisions (defaults taken)

- **Q1 — Kalman (angle + bias) is the default tilt estimator.**
  - The accelerometer measurement is gated or inflated when |a| differs from 1 g by more than 0.15 g.
  - The complementary filter is compared (AC3); if the Kalman filter is worse, ship the complementary filter and report it.
- **Q2 — No kernel exit hook.** The residual cases are documented, and `bala_safe` runs at boot.
- **Q3 — Signs are settled motor-free in O0.** Defaults: `motor_sign = +1`, `swap = 0`, and `yaw_sign` from the right-hand rule.
- **Q4 — `imu.axes` is identity until O0 (d).**
- **Q5 — 100 Hz, range 50..200**, with the MPU DLPF at about 92 Hz.
- **Q6 — Thresholds as in AC13.** They are named constants, overridable within bounds, except the dt and I2C limits.
- **Q7 — A silent remote makes the robot stand still and keep balancing**; it does not cut the motors.
- **Q8 — The motors are enabled per launch, by a two-step action on the device.**
- **Q9 — Saving is explicit and refused while ARMING or RUN.**
- **Q10 — Tricks live in a table keyed by id.**
- **Q11 — No ABI change.** Amended 2026-12-20 (orchestrator, owner autonomy mandate): the one kernel change allowed is a `write` on `/dev/klog` with Linux `/dev/kmsg` semantics (ADR 019): each `write()` is one record, an optional leading `<N>` sets the level (default info), the record is prefixed with the writing app's name, truncated to a fixed maximum length, and rate-limited per task so an app cannot flood the ring (excess records counted and reported once). It goes through the existing VFS `write`, so no export and no `DUNEOS_ABI_VERSION` change. Host tests cover record splitting, the level prefix, truncation and the rate limit; the docs (ADR 047 table if the node's permission row changes, `docs/dev` device page) are updated. Because it changes what every board links, the LEG-37 boot run (3 cold boots, `free`, `klog` clean) passes on the M5Stack Core (/dev/ttyUSB0) and the T-Embed (USB 3-4), and on the CardPuter (USB 3-2) when connected, before merge. `bala`/`bala_safe` write their lines through it with plain `open`/`write`.
- **Q12 — The base protocol goes in `sdk/motor/`.**
- **Q13 — The category is `tools`.**
- **Q14 — `bala` ships in `apps_flash`.** If the sysbin margin or the flash-minimal rule refuses, move it to `apps_sd` and record why.
- **Q15 — Telemetry is the 2 Hz line plus the post-fault recorder.**
- **Q16 — Gains are computed offline, never inside the control loop.**
  - The default K for the default rate (100 Hz) is solved on the host from the model table and shipped as constants. `test_bala_sim` re-derives it (AC18).
  - The device runs the `sdk/control` Riccati solver only once at start, before arming, and only when the configured rate or a model parameter in `bala.conf` differs from the shipped defaults. If it does not converge, the app refuses to arm and keeps the motors at 0.
  - The 100 Hz loop only applies `u = −K·(x − x_ref)`.
  - Why: the discretisation depends on the sample period, so K is only valid at the rate it was solved for. Solving once at start covers a configurable 50..200 Hz rate and re-measured parameters at no loop cost.
- **Q17 — Where filters sit; phase lag is the enemy.**
  - **Accelerometer:** only the MPU's internal DLPF (about 92 Hz), then the Kalman measurement gate of Q1. No software low-pass in front of the Kalman filter.
  - **Tilt θ:** the Kalman output, with no filter after it.
  - **Tilt rate θ̇:** raw gyro minus the Kalman bias estimate. Nothing else, apart from the hardware DLPF.
  - **Wheel speed ṗ:** the base already returns counts since the last read, so speed is counts/dt with no differentiation. It is quantised, so it goes through one first-order low-pass with fc 10-20 Hz (default 15 Hz, a named constant).
  - **Wheel position p:** the cumulative counts, unfiltered.
  - **Motor command u:** no output filter by default. Dead-zone compensation as in Scope 1.
  - **Simulation:** `test_bala_sim` models every one of these lags.
  - **Test case:** a case asserts that the total phase lag added by software filters at 5 Hz, on the θ and θ̇ paths, is 0. They are the identity, apart from the Kalman filter itself.
  - **LQR weights:** state order (p, ṗ, θ, θ̇), R = [1]. Start Q with a strong q_θ and a moderate q_θ̇, then raise q_p and q_ṗ until the position drift in S1 is met. The final values are written next to the gains (AC18).
  - **Yaw:** a separate loop, adding +w to one wheel and −w to the other, under the headroom rule of AC16. It is not part of the LQR state.
  - **Pacing:** the loop is paced by `clock_nanosleep(TIMER_ABSTIME)`, the app-side equivalent of `vTaskDelayUntil` (which apps cannot call).

## Board-run findings of 2026-12-20 (orchestrator, M5Stack Core, branch at 9b871a65, `tests/board/bala-headless.yaml`)

33 of 36 steps passed: `bala_safe: base zeroed` at each of the three boots, `bala: motors 0 (stop)` written through the new `/dev/klog` write, kill and stop paths, `free` 67300 B internal, boot stack peak 4320 of 5632, 0 `alloc failed` after boot. Three failures, to fix in this spec before merge:

- [x] AC39 — **`bala probe` cannot load beside the launcher.** Both probe steps end with `E duneos/loader: alloc failed: exec pool 37276 B (largest free extent 24384 B, free 24384 B)` and `bala: cannot start (Not enough space)`, exit 126, because the launcher holds the exec pool. Decide and apply the right fix, in this order of preference: make `bala` smaller (37 KB of code is large for this app: check what the SDK pieces pull in, `-Os`, the simulator or model code that must not be in the device image, unused UI); if it still cannot fit beside the launcher, the app is launched the way the board's RAM allows and the script follows that (e.g. `stop launcher` before `bala probe`, documented in the app's docs). The probe steps pass on the board.
- [x] AC40 — **`/tmp/bala.txt` is empty** 5 s after `run -b bala` (launcher stopped, motors off), so step H3 fails (`motors=off`, `overruns`, `i2c_err`, `dt_max_us` patterns). Find why (not written, written then truncated, tmpfs chunk rule of the ADR 034 addendum, write period, file opened before the first record) and fix it; the H3 patterns match on the board.
- [x] AC41 — The whole `tests/board/bala-headless.yaml` passes on the M5Stack Core (`--port /dev/ttyUSB0`), motors never enabled. The orchestrator runs it; the Builder cannot.
  - **Result 2026-12-20 (orchestrator):** 37 passed, 0 failed. Probe: `imu: who=0x71 ok`, `base: ok`, `cycle_us mean=2745 max=3099`. 60 s run: `motors=off`, `dt_max_us=11135` (≤ 15000), `overruns=00000`, `i2c_err=00000`, `calib=ok`. Three boots with no `alloc failed` and 8 `base zeroed` lines.
  - **H6:** `free` went from 67300 B to 64272 B (−3028 B). A control run on the same board with no bala (`stop launcher`, `start launcher`) costs −2116 B on its own: the restarted launcher's 6144 B heap falls back from the fragmented arena to the kernel heap (`heap 6144 B (heap)` instead of `(arena)`). That leaves about 912 B for bala, which is under 1 KiB. The launcher restart fallback is pre-existing, is not bala's, and is left as an open supervisor finding.
