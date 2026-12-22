# SPEC — BALA-03: bala as a toy, with every run recorded to SD, the base kept awake, and driven from the phone

Status: APPROVED
Blocking questions: none
Files scope: profiles/**, apps/system/bin/tail/**, kernel/duneos_kernel/src/drivers/**, kernel/duneos_kernel/src/fs_perm.c, kernel/duneos_kernel/Kconfig, docs/adr/047-*.md, specs/SPEC-bala-03-usable-toy.md, apps/user/bala/**, sdk/sensor/**, sdk/motor/**, sdk/control/**, sdk/i2c/**, kernel/duneos_kernel/include/duneos/thread_place.h, kernel/duneos_kernel/include/duneos/abi.h, kernel/duneos_kernel/include/duneos/osal.h, kernel/duneos_kernel/src/thread_place.c, kernel/duneos_kernel/src/osal_freertos.c, kernel/duneos_kernel/src/osal_pthread.c, kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/src/symbols.c, kernel/duneos_kernel/sources.cmake, kernel/duneos_kernel/CMakeLists.txt, kernel/duneos_kernel/src/drivers/i2c_bus.c, kernel/duneos_kernel/src/drivers/i2c_bus.h, kernel/duneos_kernel/src/drivers/drv_i2c.c, kernel/duneos_kernel/src/drivers/i2c_recover*, arch/xtensa_esp32s3/hal/hal_i2c.c, boards/m5stack-core/board.yaml, boards/m5stack-core/ram_budget.yaml, tests/host/**, tests/board/**, tools/dbt/**, docs/**, ROADMAP.md, project/roadmap/**, CHANGELOG.md, .github/workflows/ci.yml, .knowledge/**, mkdocs.yml, kernel/duneos_kernel/include/duneos/hal_i2c.h, project/net-ram-ledger.md
Delivered when: the verifier approves AC1-AC27, every host and build gate passes, the headless board runs on the M5Stack Core (motors off) pass on a build of this branch, and the owner-present session AC28 has passed (it ends with five minutes of driving from the phone). Nothing is merged into main before all of that (owner, 2026-12-21: no untested work in main, a green CI is never enough).
Verified: factory-run-20261222-011921

## Context

**Owner direction (2026-12-21, at the bench).** It overrides SPEC-bala-01 and SPEC-bala-02 wherever they conflict:
- bala is a toy. You start it from the launcher, hold the robot upright on the floor and let go: it balances.
- No fault needs a relaunch. Every threshold lives in `/data/bala/bala.conf`.
- Recordings go to the SD card only, never to flash.
- bala stays small: the M5 exec pool has a few hundred bytes left.

The three goals, in priority order:
1. Data first.
2. The base must not fall asleep.
3. Drive it from the phone.

**Starting point: branch `fix/bala-self-start`** (main plus `95752951`, `17f4ea2f`, `c8122868`). It already has:
- motors enabled at launch (`bala.c`, `bala_run_set_enabled(&s_run, true)`), with arming only when calm (`bala_ctrl.c` `calm()`);
- calibration that retries while the robot moves, then accepts a hand-held robot (`calib_still`, `calib_hand`, `CALIB_STRICT` 3);
- the conf keys `arm_lean`, `arm_rate`, `arm_time`, `fall_lean`, `calib_still`, `calib_hand`, `osc_min`, `osc_step`, `gain`;
- an oscillation detector that lowers the gain scale (`osc_step()` / `osc_lower()`);
- RUNAWAY and I2C faults that become a fall. Only `BALA_FAULT_DT` still latches (`fault()`);
- no LQR solver on the board (`bala_ctrl_cfg_solve` returns `-ENOTSUP` there).

Thresholds still hard-coded in `bala_ctrl.h`:
- `BALA_ARM_SPEED`, `BALA_OSC_GROWTH`, `BALA_OSC_SWINGS`, `BALA_GAIN_MIN`;
- `BALA_RAMP_S`, `BALA_HOT_S`, `BALA_RUNAWAY_FRAC`;
- `BALA_DT_MAX_PERIODS`, `BALA_I2C_FAIL_MAX`;
- `BALA_TRIM_STEP_DEG`, `BALA_TRIM_MAX_DEG`, `BALA_TRIM_RATE_DPS`, `BALA_TRIM_FREEZE_LEAN`.

`bala_conf.c` also bounds `trim` with a literal ±10000.

**Data today.** `bala_log.h` keeps a ring of `BALA_REC_N` 400 samples (`BALA_REC_BYTES` about 6.4 KiB, allocated from the pool at start).
- A sample holds lean, rate, position, speed, the two commands before dead-zone compensation, dt, mode and flags.
- It has no time stamp, no command after compensation, no gain, no trim and no remote command.
- `dump_recorder()` in `bala.c` writes it as `/sd/bala/fault-<n>.csv` only on a RUN or ARMING → FALLEN edge, or on FAULT.

At the bench nothing was ever written: `/sd/bala` was never created. The code does not show why. The tree has no command that pulls a file over the serial shell: `dbt shell run`, `script` and `klog` exist (`tools/dbt/cli.py`), and the board has a `cat` bin. Pillow is pinned in `tools/constraints.txt`.

**The base goes to sleep.**
- Owner finding: the base runs on its battery and sleeps after a long time with nothing received. Its physical button wakes it.
- Effect today: bala sees a missing base and exits with code 3 at launch (`bala.c` `leave("start", 3, ...)`). The control loop gets I2C errors and falls.
- The tree has no source on the base sleeping or on keeping it awake:
  - `sdk/motor/include/duneos/m5bala.h` documents only the motor register (0x00) and the counts register (0x04) at address 0x56. It says the base "keeps its last motor command when nobody talks to it".
  - `sdk/sensor/libip5306.c` reads only 0x70, 0x71 and 0x78. It cites M5Stack's `src/utility/Power.cpp` as the source of those register meanings.
- Code fact: the loop reads the counts every period, but it writes the motors only when the command is non-zero or changes (`bala_run.c`, the `write` condition). In IDLE or FALLEN the base gets reads and no writes. With the motors still, the drive's load is also at its lowest.
- So two hypotheses fit, and neither is proven:
  - (a) the base's controller counts only writes;
  - (b) the IP5306 boost switches off under light load.

**Bus.** `hal_i2c.c` bounds every transfer and calls `i2c_master_bus_reset` on a timeout. `I2C_RESET` re-initialises the bus with no SCL clock-out. `test_hal_i2c_bounded.py` records that a slave holding the bus was seen once (LED-02). The bench also logged `I2C software timeout` and `GPIO 21/22 is not usable`. A base without power can clamp SDA and SCL. Bus recovery is therefore a secondary item.

**The phone remote.**
- BALA-02 (`bala --remote`, the page at `sdk/net/www/drive_remote.html`) is merged.
- NET-RAM-04 AC18 saw the control loop overrun beside WiFi: `dt_max_us=63143`, which latched FAULT.
- `factory/bala-net-01` (unmerged, WIP) diagnoses this:
  - H1: the pthread gets the default priority 5 with no affinity, below lwIP at 18.
  - H2: with no SD card, `dlog` writes to flash.
- Its H1 fix:
  - `kernel/duneos_kernel/include/duneos/thread_place.h` and `src/thread_place.c`, the pure `duneos_thread_place()`;
  - the OSAL and supervisor hooks;
  - `tests/host/test_thread_place.c`;
  - bala's thread at priority 20 on core 1, an additive ABI bump.
- H2 disappears with an SD card: `sdk/log/dlog.c` writes to `/sd/log` whenever `/sd` is mounted, and recording needs an SD card anyway.
- The rest of BALA-NET-01 (soft-AP, tetris, residue, tooling, `run -b` stdout) does not serve this spec.

**Size.**
- `exec_keep_bytes: 47216` in `boards/m5stack-core/board.yaml` equals bala's text.
- In `ram_budget.yaml`, the M5 boot set takes 68388 B of the 68832 B pool: 444 B spare.
- `heap_size: 32768`.

**Automation.** Bare `bala` now enables the motors, yet `tests/board/bala-headless.yaml` and `bala-remote-headless.yaml` run `run -b bala` and `run -b bala --remote`. `tools/dbt/tests/test_bala_board_scripts.py` still allows that.

**Knowledge base.** No rgkb note covers bala, I2C or the IP5306 (queried).

"exec" below means the `text` figure (`.text` + `.literal`) printed by `python3 tools/dbt.py info` in `apps/user/bala` for an `m5stack-core` build.

## Scope

1. **Data**:
   - a streamed run recording on SD, from launch to exit, at the control rate, replacing the fall dump;
   - `dbt bala pull` and `dbt bala analyse` (metrics and a PNG);
   - replaying a recording into the simulator to fit the model and re-solve K offline into `bala_gains.h` and `bala_model.c`.
2. **Base awake**:
   - find, with a cited source, what keeps the base awake, and do it while bala runs;
   - when the base does not answer, tell the person to press its button and keep retrying;
   - secondary: bounded bus recovery.
3. **Phone**:
   - fold in BALA-NET-01's thread placement (H1) only;
   - no flash write during a run;
   - the final session drives from the phone.
4. **Kept from the earlier draft**:
   - no fault that needs a relaunch;
   - every threshold in bala.conf;
   - one-press balance-point capture, with the trim-learning sign checked;
   - a plain-words screen;
   - `--motors-off` for automation;
   - the oscillation detector's mismatch scenario;
   - the exec budget.

## Acceptance criteria

### 1. Data

- [ ] AC1 — **Fields, header and footer.** The run file is text (CSV, Q2) with these columns, in fixed point:
  - `t_ms`, `mode`, `fault`;
  - `lean_cdeg`, `rate_cdps`, `pos_mm`, `vel_mmps`;
  - `u_l`, `u_r` (commands before dead-zone compensation) and `c_l`, `c_r` (after it), in thousandths;
  - `gain_pct`, `trim_user_cdeg`, `trim_learned_cdeg`;
  - `cmd_speed`, `cmd_turn` (the arbitrated command, in thousandths) and `src` (the command source);
  - `dt_us`.

  The header lines start with `#` and hold:
  - every bala.conf value, in the exact text `bala_conf_write` produces;
  - the build id (Q3), `DUNEOS_VERSION_STRING`, the ABI version and the rate;
  - the K vector in use.

  The last line is `# end rows=<n> drops=<n>`.

  `tests/host/test_bala_rec` (new, in the `TESTS` list) builds a recording from known samples and checks every column, the header against `bala_conf_write` of the same config, and the footer counts. The committed golden file `tests/host/data/bala_run_sample.csv` is produced byte for byte by this test.
- [ ] AC2 — **Streamed through a bounded buffer; the loop never blocks.**
  - The control thread pushes one binary sample per period into a fixed ring, allocated once from the pool at start. The ring size comes from `rec_buf_ms` (Q4).
  - The push takes only the existing snapshot mutex and never makes a file call.
  - The UI task drains the ring, formats the rows and writes them in chunks of at most `rec_chunk` bytes per tick.
  - When the ring is full, a sample is dropped and counted, never waited for.

  `test_bala_rec` checks:
  - with a drain at least every 100 ms at 100 Hz and a fake writer of zero latency, 10 000 samples give `drops=0` and 10 000 rows in push order;
  - with a fake writer that stalls longer than the ring holds, the push returns at once, drops are counted exactly, and the rows that are written stay in order;
  - a pytest check (`tools/dbt/tests/test_bala_app.py`, reading the git index) finds no `open`, `write`, `close` or `mkdir` call reachable from `bala_run.c`.
- [ ] AC3 — **Split by size, closed on every exit.**
  - Files are `/sd/bala/<run>-<part>.csv`. `<run>` is the next free 4-digit number; `<part>` starts at 0 and the next part opens at `rec_split_kb`.
  - Every part carries the header, and every part but the last ends with `# cont`.
  - The recording runs from launch to exit, and every exit path writes the footer and closes the file.

  `test_bala_rec` checks the split over a fake filesystem rooted in a temporary directory the test creates:
  - the file names;
  - the header repeated in each part;
  - the row continuity across parts;
  - the footer written by the shutdown path.
- [ ] AC4 — **SD only, never flash; klog lines.**
  - A pytest check reads `apps/user/bala/*.c` from the git index. Every `open` with a write flag, and every `mkdir`, must target one of:
    - the recording path (prefix `/sd/bala/`);
    - `/tmp/bala.txt`;
    - `/dev/klog`;
    - the bala.conf path from `duneos_data_path`, written only by the menu save and the capture of AC17.
  - With no SD card, bala runs, shows `no SD: not recording` and writes nothing.
  - `test_bala_rec` captures the klog sink and finds:
    - `bala: rec <path>` at each open;
    - `bala: rec <path> closed rows=<n> drops=<n>` at each close;
    - `bala: rec skipped: no SD`;
    - `bala: rec failed: <step> errno <n>`.
- [ ] AC5 — **The fall dump is gone.** `BALA_REC_N`, `bala_rec_path`, `fault-<n>.csv` and `dump_recorder` are removed, and their tests are replaced by AC1–AC4.
  - The root cause of "never wrote to SD" is stated in the commit message and in `CHANGELOG.md`, in terms of the code path.
  - The new ring's pool allocation is at most 6416 B + 1024 B. The `bala_heap_size` row in `ram_budget.yaml` is re-derived.
- [ ] AC6 — **`dbt bala pull`.**
  - It lists `/sd/bala/` over the serial shell, fetches each file with `cat`, and writes it under a local directory (default `bala-runs/`).
  - It verifies each file against its footer (`rows` against the row count; a part missing `# end` or `# cont` is reported as truncated).
  - It skips files already fetched whole.
  - `--from <dir>` reads a card mounted on the PC instead.

  `tools/dbt/tests/test_bala_data.py` checks this over a fake shell transport that serves the golden file, a truncated copy and a split pair. It enters through `dbt.cli.main()` and never through `tools/dbt.py`.
- [ ] AC7 — **`dbt bala analyse <file|dir>`.** It prints, per RUN segment and for the whole run:
  - the oscillation frequency of the lean (Hz) and its growth (ratio of successive peak amplitudes);
  - the true balance lean (the mean lean in RUN where |speed| and |cmd| are small);
  - the saturation share (fraction of RUN rows with |c| ≥ 0.999);
  - the loop jitter (dt p50, p99 and max, and the overruns);
  - the estimated delay, from the lag of maximum correlation between the command and the lean acceleration.

  `--png <path>` writes, with Pillow, a plot of lean, command and gain against time with the segments marked.

  `test_bala_data.py` builds synthetic recordings in `tmp_path` whose truth it knows and checks:
  - a 2.5 Hz sine growing 1.2× per cycle gives a frequency within ±0.1 Hz and a growth within ±0.05;
  - a +8° offset gives a balance lean within ±0.3°;
  - 30 % of rows saturated gives a share within ±1 %;
  - a known dt distribution gives exact percentiles;
  - a 20 ms command-to-response lag gives a delay within ±10 ms;
  - the PNG exists, decodes, and its size matches the requested one.

  The golden file of AC1 parses without error, so the C writer and the Python reader agree.
- [ ] AC8 — **Replay, fit and re-solve.**
  - `test_bala_sim` gains a replay mode (`BALA_SIM_REPLAY=<file>`). It drives the plant with the recorded commands from the recorded initial state.
  - A fit searches the motor gain (`t_stall`), the dead zone (`dz`) and the sensor delay, minimising the lean error against the recording.
  - It writes a candidate model and gains (`BALA_SIM_FIT_OUT=<dir>`: `bala_model_fit.h` and `bala_gains.h`, re-solved with `bala_model_gains`). It never overwrites the tree's files.
  - `dbt bala fit <file>` wraps this; it is a host-only build.

  A host test generates a recording from a known truth (`t_stall` ×1.5, `dz` 0.15, delay 20 ms), runs the fit, and checks:
  - `t_stall` and `dz` within ±10 %, the delay within ±5 ms;
  - the re-solved K stays up in `test_bala_sim` under that truth for 30 s.

  `docs/dev/` describes how adopting a fit updates `bala_model.c` and `bala_gains.h` together, so that `bala_ctrl_cfg_solve` keeps its shipped-gains path.

### 2. Base awake

- [ ] AC9 — **The mechanism, with its source.** The builder settles hypothesis (a) or (b), or both, from external sources and records which in `docs/dev/sdk/motor.md`. Sources include M5Stack's M5Bala firmware and library, M5Stack's `src/utility/Power.cpp`, and the IP5306 datasheet.
  - Every register, bit and timing used is cited in a code comment (source and section), next to the constant.
  - No register appears without a citation. A pytest check reads `sdk/motor/libm5bala.c` and `sdk/sensor/libip5306.c` from the index and fails on a register constant with no `source:` comment on its line or the line above.
  - If no source settles it, the builder records that, implements both candidates behind conf keys, and AC28(c) decides.
- [ ] AC10 — **Kept awake while bala runs.**
  - While bala runs, in every mode and including motors-off, the keep-alive runs at its cited period: a periodic write to the base, the IP5306 boost keep-on (read-modify-write, verified by read-back), or both.
  - It runs from the control thread with no added wait. Its period is the key `keepalive_ms`.
  - It stops at exit. Whether an IP5306 setting is restored at exit is Q6.

  A `test_bala_run` case over stubbed I2C checks:
  - in IDLE and FALLEN with the motors at 0, the keep-alive traffic has the configured period (±1 period);
  - the IP5306 write, if used, changes only the cited bit;
  - the exit path restores it as Q6 decides.
- [ ] AC11 — **The base does not answer: tell the person, keep retrying.**
  - At launch and during a run, a base that does not acknowledge while the IMU answers shows `BASE ASLEEP` with the instruction "Press the button on the base".
  - bala retries every `retry_ms`; a retry re-probes the base and re-zeroes the motors.
  - An IMU that does not answer shows `SENSOR PROBLEM`, "Sensor not answering, retrying", and the IMU is re-initialised on each retry.
  - bala never exits on either. The motors stay at 0 until the base answers and the robot re-arms through STAND UP and ARMING.

  A host test with stubbed open, probe and IMU init failing N times then succeeding checks:
  - N+1 attempts, the right screen state on each, and no terminal return;
  - re-arming is possible afterwards.

  A pytest check on `bala.c` (git index) fails if any exit path after the display opens carries a code other than: 0 (user exit, stop), 4 (thread or ring allocation), 10 (no display) or 11 (no input).
- [ ] AC12 — **Secondary: bounded bus recovery.**
  - A host suite `tests/host/test_i2c_recover` runs the shipped pure sequence over stubbed pins:
    - SDA released after k ≤ 8 clocks gives k clocks, then a STOP, then 0;
    - SDA high from the start gives no clock, a STOP, then 0;
    - SDA stuck gives exactly 9 clocks, a STOP attempt and a negative errno;
    - the total requested delay is ≤ 1000 µs at 100 kHz.
  - `I2C_RESET` and a timed-out transfer run it at most once per failed transfer, then re-initialise.
  - A stub-HAL host test with one transfer thread and one reset thread (1000 resets) never reaches a handle that has been deinitialised.
  - `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for `m5stack-core` and `m5stack-cardputer`.
  - `nm` of the M5 kernel ELF lists the recovery function.
  - `test_hal_i2c_bounded.py` still asserts that no transfer waits forever.
  - This item may land last. It must not delay AC1–AC11.

### 3. Phone

- [ ] AC13 — **Thread placement, folded in from BALA-NET-01.**
  - The pthread wrapper honours `attr->schedparam.sched_priority` through the pure `duneos_thread_place()`. The content is identical to `factory/bala-net-01`'s `thread_place.h` and `thread_place.c`:
    - the priority is clamped below the WiFi task;
    - the core hint is dropped on a single-core chip.
  - bala's control thread asks for priority 20 on core 1.
  - `tests/host/test_thread_place` exits 0.
  - The change is an additive `DUNEOS_ABI_VERSION` bump, stated in the PR and in CHANGELOG. bala's `required_abi_version` follows it.
  - A pytest check on `bala_run.c` (git index) finds the placement request.
- [ ] AC14 — **No flash write during a run.** With `/sd` mounted:
  - bala writes nothing under `/data` except on the menu save or the capture, both refused while ARMING or RUN (`bala_conf_save_allowed`);
  - `dlog` resolves to `/sd/log`.

  A `test_dlog` case (an existing suite, or a new one) checks the SD choice with a mounted fake `/sd`.

### Kept

- [ ] AC15 — **No fault needs a relaunch (Q1).** In `test_bala_ctrl`, every `bala_fault_t` (DT included) zeroes the output in the same step. The robot re-arms through IDLE and ARMING once the cause is gone for `arm_time`. `test_e_bad_dt_faults_for_good` is replaced by this test.
- [ ] AC16 — **Every threshold in bala.conf.**
  - Each constant listed in Context, plus `trim_max`, `rec_buf_ms`, `rec_chunk`, `rec_split_kb`, `keepalive_ms`, `retry_ms` and `capture_time`, is a key. Its default equals today's value (or the documented default for new keys), and its range is written in `bala_conf.h` and `docs/user/bala.md`.
  - `test_bala_conf` checks, for every key: the default, an in-range value applied, an out-of-range value rejected and the previous value kept, and an exact round trip.
  - A config populated with every value at its longest form fits the buffer `bala.c` reads into.
  - A pytest check (git index) fails if a `#define BALA_*` threshold is used in `bala_ctrl.c`'s decisions without a `bala_ctrl_cfg_t` field filled from `bala_conf_t`. Physical constants are exempt through an allowlist in the test.
- [ ] AC17 — **Balance-point capture and trim sign.**
  - With the motors off, a short press of NEXT on the main screen (Q5) averages the lean over `capture_time`. If every sample's `|rate|` is below `arm_rate` and `|lean|` is at most `trim_max`:
    - the user trim becomes that average and the learned trim becomes 0;
    - bala.conf is written with `trim = <value>` and every other key unchanged.
  - Otherwise the status line gives a distinct refusal reason.
  - Host tests in `test_bala_ctrl` and `test_bala_conf` check:
    - the accepted case, each refusal, and the key mapping with the motors on and off;
    - trim, learned trim and capture are each clamped to ±`trim_max`.
  - `test_bala_sim` adds a centre-of-mass offset of +8° and −8°, released at trim 0. In each, the robot stays up 60 s and the learned trim ends within 1.0° of the true balance lean, with the same sign. S4 still passes.
- [ ] AC18 — **The detector acts before the fall.** A `test_bala_sim` scenario uses truth `t_stall` ×1.5 and a 20 ms IMU delay. *Amended by the orchestrator after fix round 2:* that alone is stable in the simulator, so the scenario adds a fixed drive delay, a named constant in the test, chosen clearly past the stability edge and not at it. The test runs at least 5 fixed seeds.
  - With `osc_step = 100` (off, Q7), the robot falls in **every** seed.
  - With the defaults, in **every** seed the robot stays up 30 s, the gain ends below 1.0, and the first reduction comes before |lean| exceeds half of `fall_lean`, with at least 1° of margin in each seed.
  - The two rules above must hold together at the same drive delay. If no delay satisfies both, the detector is too slow: fix the detector, not the scenario.
  - In S1–S6 and S10 the gain stays 1.0.
- [ ] AC19 — **Plain-words screen.** A pure, host-tested function maps (mode, fault, motors, base state, IMU state, recording state) to a headline and an instruction. The headlines are:
  - HOLD STILL, STAND UP, ARMING, RUN, FALLEN;
  - MOTORS OFF (never STAND UP when the motors are off);
  - BASE ASLEEP, SENSOR PROBLEM.

  Each headline has a non-empty instruction, and every string fits 320 px at the main screen's font.
- [ ] AC20 — **Automation keeps the motors off.**
  - `bala --motors-off [--remote [--port <n>]]` starts with the motors disabled (`test_bala_cli`).
  - `test_bala_board_scripts.py` refuses `bala` and `bala --remote …` without `--motors-off`. A perturbation script containing `run -b bala` makes it fail.
  - The `tests/board/bala-*.yaml` scripts are updated, and their RULE comments state the new rule.
- [ ] AC21 — **Already on the branch, under test.**
  - `test_bala_ctrl`: motors enabled from the first step, at 80° or lying flat never arms; calm and upright for `arm_time` gives RUN, with a non-default config.
  - `test_bala_run`: a gyro between `calib_still` and `calib_hand` is refused for 3 tries and accepted on the 4th; above `calib_hand` it retries and never fails.
  - `test_bala_ctrl`: a runaway gives FALLEN, then RUN again after standing up.
  - `nm` of the M5 `app.elf` lists no `bala_model_gains`.

### Size, gates and docs

- [ ] AC22 — **Exec budget.**
  - The PR body has a table with one row per commit: exec before, exec after, delta.
  - exec at the head is at most exec at `c8122868` + 444 B. The target is at most the base.
  - If exec changes, `exec_keep_bytes` and the `ram_budget.yaml` pool rows are re-derived in the same change, and their tests pass.
  - `nm` of the M5 `app.elf` shows no function that nothing calls. Q8 covers what happens if the cap is not met.
- [ ] AC23 — `make -C tests/host test`, `python3 tools/dbt.py test` and `python3 tools/dbt.py buildall` pass, run after committing.
- [ ] AC24 — `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for `m5stack-core` and `m5stack-cardputer`.
- [ ] AC25 — The `.github/workflows/ci.yml` pytest floor is raised by exactly the number of pytest tests added, with a comment line in the existing style.
- [ ] AC26 — **Docs.**
  - `docs/user/bala.md` covers:
    - how to play: launch, hold upright, let go;
    - each headline;
    - the base button;
    - the balance-point capture;
    - every bala.conf key;
    - recordings on SD and how to pull and analyse them;
    - driving from the phone.
  - `docs/dev/` covers the recording format, `dbt bala pull`, `analyse` and `fit`, the base keep-alive with its sources, and the thread placement.
  - No page carries a ticket ID (`test_wiki_is_product_docs.py` passes).
- [ ] AC27 — **Records.**
  - `ROADMAP.md` has a BALA-03 row, priority 1, naming its relation to BALA-NET-01 (H1 folded in).
  - `CHANGELOG.md` has an entry.
  - `project/roadmap/board-runs-pending.md` lists AC28.

### Owner-present session (the orchestrator, M5Stack Core on the M5Bala base, SD card in, on the floor)

- [ ] AC28 — Steps:
  - (a) Start from the launcher, hold the robot upright and let go: it balances for 60 s.
  - (b) `dbt bala pull`: the run file exists, its footer shows `drops=0`, and its header holds bala.conf and the build id.
  - (c) Leave the robot fallen and idle for longer than the time the base took to fall asleep at the bench: it stays awake. Then switch the base off with its button: the screen shows BASE ASLEEP. Press the button again: it reaches STAND UP without a relaunch.
  - (d) Capture the balance point with the motors off: bala.conf gets the new `trim`, and the robot balances near that lean.
  - (e) `dbt bala analyse` prints the metrics and writes the PNG for that session.
  - (f) No file under `/data` changes across the session, except through (d).
  - (g) Three cold boots each on the Core and the CardPuter (kernel change, LEG-37).
  - (h) Last step: `bala --remote` on the station network, driven from the phone for 5 minutes. No fall that is not the driver's doing, and the recording of that run shows `overruns=0`, dt max at most 15000 µs and `drops=0`.

## Out of scope

- bspgen-generated files. `board.yaml` changes only for `exec_keep_bytes`.
- Everything else in BALA-NET-01: soft-AP URL, tetris, CardPuter residue, `run -b` stdout, stop latency, tooling ports, itemisation.
- The remote's protocol and page.
- `bala_safe`.
- LED behaviour.
- New tricks or menu features beyond the capture.
- A runtime solver on the board.
- Any automated step that enables the motors.

## Risks

- **SD stalls on the UI task.** A FAT cluster allocation can stall a write for hundreds of ms. The UI task also serves the remote's HTTP server, so a phone command can age past `cmd_timeout` (300 ms) and stop the drive. This is why the chunk cap exists (`rec_chunk`); AC28(h) measures it.
- **The SD and the display share SPI3.** The two are serialised in the same task, and recording costs display time.
- **Pulling over serial is slow.** About 9 KB/s of rows at 100 Hz against about 11 KB/s on a 115200 serial line: a 5-minute run takes minutes to pull. That is why `--from <dir>` exists.
- **Writing the IP5306.** This chip powers the Core. A wrong bit can cut power or stop charging, which is why read-modify-write, read-back and a cited source are required. The keep-on also defeats battery saving while bala runs.
- **The keep-alive mechanism may be unknowable from public sources.** AC9 then falls back to both mechanisms and the bench.
- **The fit is only as good as the recording.** Falls and saturation segments bias it. Adopting a fit changes the shipped model and gains together (AC8).
- **The ABI bump collides with BALA-NET-01's.** The thread-placement content is identical, so whichever branch merges second takes the next number and drops the duplicate hunk.
- **Exec.** The streamed writer, the keep-alive, the retry states, the new keys and the screen strings all add code against 444 B. The fall dump's removal is the main offset. Further offsets: moving the conf writer onto the parse table, and deleting dead code.
- **Pool.** The ring, the 8 KiB stack, the remote and httpd must all fit `heap_size: 32768` (AC5's bound).
- **Hard-Won Lessons:**
  - a guard behind `#if` that compiles to nothing (`nm` checks);
  - tests that read gitignored files (fakes and tmp dirs only);
  - measuring before committing;
  - tests that run the project's CLI (use `dbt.cli.main()`);
  - LEG-37 on a kernel change.

## Open questions

- Q1 — Should the DT fault still latch?
  Default: no. It zeroes the motors and the robot re-arms (owner: never latch).
- Q2 — Text or binary recording.
  Default: text CSV with fixed-point integers. It can be pulled with the existing `cat`, read by hand, and needs no new bin.
- Q3 — The build id.
  Default: `dbt build` passes the git short hash, plus `+dirty` when the tree is dirty, as a define that bala prints in the header. This is rodata, not exec.
- Q4 — Ring size.
  Default: `rec_buf_ms` 1500 at 100 Hz, which stays within AC5's pool bound. A rate change rescales the ring in samples, never past the bound.
- Q5 — The capture button.
  Default: a short press of NEXT on the main screen with the motors off. It is one press and adds no menu row.
- Q6 — Restoring the IP5306 setting at exit.
  Default: yes, restore the value read at start, so normal battery saving comes back.
- Q7 — Switching the detector off.
  Default: widen the `osc_step` range to 50..100, where 100 means off.
- Q8 — If AC22's cap cannot be met.
  Default: delete dead code, then move the conf writer onto the parse table. If it still does not fit, the builder stops and reports the gap. The first features offered for removal are the wheel test, then the tricks; the owner decides.
- Q9 — Fold in BALA-NET-01's H1 or wait for its merge.
  Default: fold in only H1, with identical content (AC13). The rest of BALA-NET-01 is larger and does not serve this spec.
- Q10 — Where the analyser and the fit live.
  Default: `tools/dbt/bala_data.py` (Python, Pillow) for pull and analyse. The fit lives in the host C simulator, wrapped by `dbt bala fit`.


## Owner decisions after drafting (2026-12-21)

- **Live data: a RAM buffer file read with `tail -f` (owner, 2026-12-21).** bala writes the live records (AC1 format) into a bounded buffer file in RAM, `/tmp/bala.live`, whose size is capped by a bala.conf key (default small, cost stated, RAM is the priority). When the cap is reached, the oldest records are dropped. It is freed at exit. The person reads it live through the shell with `tail -f /tmp/bala.live`. The SD keeps the complete run separately (AC1-AC5).
  - AC-LIVE1: a generic `tail` command in `apps/system/bin/tail` supports `-n <lines>` and `-f`. It follows a file as it grows, and also when the writer drops the oldest part (it detects a shrink or rewrite and continues from the newest data). It ends on Ctrl-C or SIGTERM, leaving the shell usable. It has no bala-specific code. Host test of its follow logic; manifest permission FS_READ.
  - AC-LIVE2: bala's writes to the buffer file never block the control loop: they are drained from the same bounded ring as the SD writer, on the UI task. Drops are counted in the footer and in klog.
  - No dbt command is added for bala. `dbt bala pull`, `dbt bala analyse`, `dbt bala fit` and `tools/dbt/bala_data.py` are removed from the scope and from the tree, with their tests. Any analysis or fit tool belongs to the app (`apps/user/bala/tools/`) and is added only if the owner asks. AC6, AC7 and the `dbt bala fit` part of AC8 are dropped. The sim replay stays a host test only.
  - No new kernel device node: the pipe node of the earlier draft is dropped, and the kernel driver and fs_perm scope added for it is not used.
  - WiFi never carries the measurements: it is only for the phone remote.
- **Builders and verifiers never run `git reset`, `git checkout -- <path>`, `git restore` or `git worktree remove`.** Scratch worktrees under `DuneOS.harness-wt/_tmp/wt/` are left for the orchestrator.


## Orchestrator decisions after cycle 1 (2026-12-21)

- **Exec budget (Q8):** remove the wheel test and the tricks, with their menu rows, keys, docs and tests. bala is a toy that balances and drives; those were extras. If it still does not fit beside WiFi on the M5, remove more of the same kind (features nobody asked for), never the recording, the keep-alive, the remote or the screen states. State each removal and its saving in the PR.
- **Live data:** see the owner decision above (`/tmp/bala.live` and a generic `tail -f`). The Files scope gains `apps/system/bin/tail/**`.
- **Base keep-alive sources (AC9):** M5Stack publishes the IP5306 handling of the Core in its Arduino library (`M5Stack`, `src/utility/Power.cpp`, for example `setPowerBoostKeepOn`), and the M5Bala base code in its M5Bala repository. Fetch them, cite them (repository, file, function) next to each constant, and implement the keep-on from them. If a source cannot be fetched, implement both candidates behind conf keys as the spec says; never skip AC9/AC10.
- **Order for this cycle:** remove the dbt bala commands first, then close AC22 (size), AC9/AC10 (keep-alive), AC-LIVE, then AC17/AC18 (sim scenarios), then AC8 (replay and fit), and AC12 (bus recovery) last.
- `apps/user/bala/.harness/` is scratch: leave it untracked. Never run `git reset`, `git restore`, `git checkout -- <path>` or `git worktree remove`.

## Builder notes after fix round 2 (2026-12-21)

- **Keep-awake (AC9/AC10).** No network source was reachable in this cycle, so the fallback of AC9 is applied: both candidates ship behind the `keep_mode` key (1 zero write to the base, 2 the IP5306 boost keep-on, default 3), and the owner session AC28(c) decides. The IP5306 address 0x75, register 0x00 (SYS_CTL0) and bit 0x02 (boost keep-on) are from memory of M5Stack's `Power.cpp` `setPowerBoostKeepOn()`, not fetched, and said so next to each constant in `sdk/motor/libm5bala.c` and in `docs/dev/sdk/motor.md`. The bit is set by a verified read-modify-write and put back at exit only when this run set it (Q6).
- **Exec (Q8).** `bala probe --watch` was removed (a debugging aid of the first app), with its tests and doc lines: -508 B. The wheel test was already gone; the tricks stay because the remote's protocol and page, out of scope here, carry them.
- **AC16/AC17.** `trim_freeze` now measures the lean from the current balance point (trim), and learning also resumes after the robot has stood still for `arm_time`: with the old reading (lean from upright) a robot whose balance point is 8 degrees off upright never learned it, which AC17 requires. The default value is unchanged (5 degrees); recorded in CHANGELOG.
- **AC18.** In the simulator, truth `t_stall` x1.5 with a 20 ms IMU delay is stable (the loop keeps its margin up to a sensor delay of about 38 ms; with the detector off the robot does not fall). The scenario therefore also gives the drive a 39 ms delay, which brings the loop to its edge (a limit cycle), and runs five seeds: the detector acts at 18.2 to 19.8 degrees, under the 20 degree bound, and with it off the robot falls in four seeds of five. The detector is unchanged: a second, earlier rule was tried (growing swings above a eighth of `fall_lean`, a mid-swing cut) and reduced the gain in the kick, speed and remote scenarios, where it must stay at 1.0.
- **AC2.** The control thread no longer reopens the IMU (`imu_open`/`imu_close`): a retry runs `imu_init_bus` on the bus the base holds, with no file call.
- **AC5 root cause and AC22 table**: `.harness/runs/pr-notes.md`.
- Files scope gained `mkdocs.yml` (the nav of the new page), `hal_i2c.h` (the recovery's declaration) and `project/net-ram-ledger.md`.

## Orchestrator decisions after fix round 2 (2026-12-21)

- The builder notes above are ratified (keep-awake fallback, the `bala probe --watch` removal, the `trim_freeze` reading, the IMU retry off the file calls, and the Files scope additions). The AC18 note no longer holds: the amended AC18 replaces it.
- **AC2 drain.** One write is at most `rec_chunk` bytes. A tick makes at most 4 such writes, and only while more than a quarter of the ring is waiting, so the recording keeps up at a slow UI loop. `bala_conf.h`, `docs/user/bala.md` and `docs/dev/bala-recordings.md` all say the same.
- **AC10 test tolerance.** A wall-clock host test may accept a gap of up to 2 periods. The tolerance is written next to the check.
- `dependencies.lock` changes during local builds: leave it modified and never commit it; never restore it with git (the guard ends the run).

## Board run findings 2026-12-22 (M5 Core, branch 6f60b7df, motors off) — must be fixed before delivery

Evidence: `/home/naej/repos/DuneOS.harness-wt/_tmp/boardruns-bala03-m5-2026-12-22.md`. The verifier approved on host tests; the board says otherwise.

- **F1 (AC1-AC4) SD recording never happens:** klog `bala: rec failed: open errno 2`; `/sd/bala` does not exist before, during or after a run although `/sd` is mounted (1.9 GB). bala must create its directory (and report a real failure on screen and in klog if it cannot). Host test that a missing directory is created; board proof: after a 60 s `bala --motors-off` run, a record file exists under `/sd/bala/` and its header and row count are printed.
- **F2 (AC-LIVE1) `tail: command not found` on the M5:** `tail` is not staged in the `m5stack-core-default` profile (nor, check, in the other profiles that ship bala). Stage it wherever a shell is shipped; profile tests updated.
- **F3 (AC-LIVE2) `/tmp/bala.live` stays empty** after 8 s of bala running. Root-cause and fix it (not assumed to be F1). Board proof: `tail -n 5 /tmp/bala.live` during a `bala --motors-off` run prints AC1-format records, and a second read a few seconds later shows newer sequence numbers.
- **F4 (note, not a failure):** bala's 32768 B heap fell back to the kernel heap (arena largest block 15872 B). State whether that is expected on the M5 and what it costs; no change required unless it breaks a criterion.
- **Board gate for the Builder:** the Builder runs `tests/board/bala-headless.yaml` and the F1/F3 proofs itself on the M5 at `/dev/ttyUSB0` (CP2104), motors always off (`--motors-off`), and puts the transcripts in its report. The Verifier re-runs them. Never touch `/dev/ttyACM*`. No sound (never GPIO 25, never /dev/dsp). Never list the SD beyond `/sd/bala`. If the base is asleep (I2C errors), stop and report: only the owner's button wakes it.

## Orchestrator note 2026-12-22 (evening)

- The M5's old SU02G card refused writes in its FAT area (`SD_SPI_R2_WP_VIOLATION`, SPEC-sd-esp32-01 Findings): F1 was the card, not bala. The owner put in a new 59.6 GiB card, formatted FAT32 `DUNEOS`; a write survives eject/remount. F1 can now be proven on the board.
- The M5's I2C bus answers nothing (`i2c scan 0` 0 devices, on main's kernel too): IMU and base checks stay BLOCKED until the owner checks the cable/base; do not count them as failures of this branch.
- First merge origin/main into this branch (MAIN-FIX-01 landed; RAM-04 may have). ABI: main is 16; PWR-03 (not merged) uses 17 — keep 17 for this branch only if main is still 16, and say so in the PR notes.
- Merge done (6535c40a): main is ABI 16 and this branch keeps `DUNEOS_ABI_VERSION` 17 (additive bump of AC-ABI); say so in the PR notes. CI FLOOR 3235 = main's 3225 + BALA-03's 10.
- Then verify round 2 (staged work) and run the M5 board gate (motors off, `--motors-off`, never a bare `bala`): `bala-headless.yaml`, the F1 proof on the new card (`/sd/bala` created, a recording kept across eject/remount), F3 `tail -f /tmp/bala.live`.
- 2026-12-22 later: the owner reseated the base; `i2c scan 0` on the M5 finds 0x56 (base), 0x68 (IMU), 0x75 (IP5306). The IMU and base checks are no longer BLOCKED (motors still off: `--motors-off` only).

## Owner run 2026-12-22 (orchestrator) — mandatory changes before any further owner session

Recording `_tmp/br/bala-rec-0001.log` (build 2397dcd7, 4 RUN segments):
- run 1 (48 s, USB cable holding the robot): 1.75 Hz oscillation 2-7°, the oscillation detector cut the gain 100 → 34 %;
- runs 2-4 (3.5 s, 1.9 s, 4.4 s) re-armed in the same process **kept gain 34 %**, swung at 0.9 Hz growing 8° → 15° and fell;
- every fall: velocity climbs to ~390 mm/s (v_cmd_max 0.40), then a backward pitch of ~200 °/s within 0.1 s.
- A second run with the cable unplugged recorded nothing: `0002-0.csv` and `0003-0.csv` are empty after a power loss.

Owner decision: the progressive gain reduction is removed.
1. **Remove the oscillation detector and every gain-lowering path** (`osc_*`, `gain_min`, `BALA_OSC_*`, `osc_step()`/`osc_lower()`), their conf keys, sim scenarios and docs. The gain is fixed by `gain` in the conf. AC rows that depend on the detector are rewritten or dropped; record which in the hand-back.
2. **Recording survives a power loss**: the recording file is flushed and fsync'd (or closed/reopened) at least once per second of data, so a power cut loses at most ~1.5 s. A board-run step (orchestrator) checks that a file written for 10 s and then interrupted by a reset (no `stop bala`) holds ≥ 8 s of rows.
3. Investigate in the simulator and the recording the fall profile (velocity ~0.39 m/s then backward pitch): is it the velocity/position terms of K braking hard, or the drive speed ceiling? Report numbers; change nothing without evidence.
