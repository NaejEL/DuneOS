# SPEC — BALA-03: bala as a toy, with every run recorded to SD, the base kept awake, and driven from the phone

Status: APPROVED
Blocking questions: none
Files scope: profiles/**, apps/system/bin/tail/**, kernel/duneos_kernel/src/drivers/**, kernel/duneos_kernel/src/fs_perm.c, kernel/duneos_kernel/Kconfig, docs/adr/047-*.md, specs/SPEC-bala-03-usable-toy.md, apps/user/bala/**, sdk/sensor/**, sdk/motor/**, sdk/control/**, sdk/i2c/**, kernel/duneos_kernel/include/duneos/thread_place.h, kernel/duneos_kernel/include/duneos/abi.h, kernel/duneos_kernel/include/duneos/osal.h, kernel/duneos_kernel/src/thread_place.c, kernel/duneos_kernel/src/osal_freertos.c, kernel/duneos_kernel/src/osal_pthread.c, kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/src/symbols.c, kernel/duneos_kernel/sources.cmake, kernel/duneos_kernel/CMakeLists.txt, kernel/duneos_kernel/src/drivers/i2c_bus.c, kernel/duneos_kernel/src/drivers/i2c_bus.h, kernel/duneos_kernel/src/drivers/drv_i2c.c, kernel/duneos_kernel/src/drivers/i2c_recover*, arch/xtensa_esp32s3/hal/hal_i2c.c, boards/m5stack-core/board.yaml, boards/m5stack-core/ram_budget.yaml, tests/host/**, tests/board/**, tools/dbt/**, docs/**, ROADMAP.md, project/roadmap/**, CHANGELOG.md, .github/workflows/ci.yml, .knowledge/**, mkdocs.yml, kernel/duneos_kernel/include/duneos/hal_i2c.h, project/net-ram-ledger.md
Delivered when: the verifier approves AC1-AC27, every host and build gate passes, the headless board runs on the M5Stack Core (motors off) pass on a build of this branch, and the owner-present session AC28 has passed (it ends with five minutes of driving from the phone). Nothing is merged into main before all of that (owner, 2026-12-21: no untested work in main, a green CI is never enough).
Verified: factory-run-20261223-023212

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
- the conf keys `arm_lean`, `arm_rate`, `arm_time`, `fall_lean`, `calib_still`, `calib_hand`, `osc_min`, `osc_step`, `gain` (the `osc_*` keys and the detector are removed since the owner run of 2026-12-22);
- RUNAWAY and I2C faults that become a fall. Only `BALA_FAULT_DT` still latches (`fault()`);
- no LQR solver on the board (`bala_ctrl_cfg_solve` returns `-ENOTSUP` there).

Thresholds still hard-coded in `bala_ctrl.h`:
- `BALA_ARM_SPEED`;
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
- [x] AC18 — **DROPPED (owner run 2026-12-22).** The oscillation detector and every gain-lowering path are removed; the gain is the `gain` key and never moves. The S11 scenario, the "gain stays 1.0" test and every `gain_end` check are removed with it.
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
- Q7 — Switching the detector off. Moot: the detector is removed.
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
- Owner run 0003 (2026-12-22, same build, gain fixed at 100 %, detector never fired): one RUN of 5.2 s from release, diverging oscillation at **1.72 Hz** (half-swing peaks 3.2, 6.5, 6.2, 9.8, 9.7, 14.4, 14.1, 16.5 … 18.7°), motor command ~13 % saturated near the end, loop dt ≤ 11 ms. The command `u` lags the lean by ~0.08-0.1 s (≈ 50-60° at 1.72 Hz). Same frequency as run 0001's first segment (1.75 Hz): the instability is intrinsic at full gain. Recording: `/home/naej/repos/DuneOS.harness-wt/_tmp/br/bala-rec-0003.log` (shell transcript; rows are the 18-column CSV lines). Use it as the first replay input of the sim fit (delay, dead zone, motor gain) and report the fitted delay and the stability margin of the shipped K against it.

## Builder notes after owner run

Done: detector and every gain-lowering path removed (`osc_*`, `gain_min`, `BALA_OSC_*`, conf keys, sim scenario S11 and the "gain stays 1.0" test, conf tests, docs, golden recording header); AC18 dropped (rows rewritten or dropped: AC18 only; AC3/AC4 keep `gain`). The recording is closed and reopened for appending after every second of data (`BALA_REC_SYNC_MS`; `fsync` is not exported to apps, so no ABI change), host-tested by `test_the_file_is_put_on_the_card_once_per_second_of_data` and `test_a_failed_reopen_fails_the_recording_and_closes_nothing_twice`. Loss on a power cut: up to 1 s of data since the last reopen plus what the ring (`rec_buf_ms`, 1.5 s) had not yet drained: about 1.5 s when the drain keeps up.

Fall profile, from the recordings (columns of `bala-rec-0001.log` rows 4912-4961 and `bala-rec-0003.log` rows 590-687; K terms recomputed from the row values with the shipped K, they reproduce the recorded `u` within about 0.05):
- Model top speed `vmax` = `w_noload * r_wheel` = 0.65 m/s; the drive torque left at speed v is `t_stall * (1 - v / vmax)`. The velocity feedback has the same sign as the command (`u = +3.67 * v * gain`): a loop gain on wheel speed of `3.67 * 0.65 * gain` = 2.4 at gain 100 % and 0.81 at 34 %. It is the usual wheeled-pendulum LQR shape, held stable only through the lean loop.
- Run 0001 (gain 34 % after the detector cut it), fall at t = 341.13-341.24 s: wheel speed was steady at 0.37-0.40 m/s (58-61 % of `vmax`) with `cmd_speed` 0; the velocity term was +1.39 raw (+0.47 after the gain), the output 0.41-0.50, never saturated. Within 0.1 s (rows 4934-4944) lean went +1.4 deg to -10.9 deg, tilt rate -32 to -223 deg/s, wheel speed 0.378 to 0.101 m/s, output +0.41 to -0.40. Terms in that window (raw, before the gain): velocity +1.39 to +0.37, lean +0.03 to -0.76, tilt rate -0.14 to -0.96. The first drop of the output (rows 4934-4937) comes from the lean and rate terms (lean 2.2 to 0.3 deg), the velocity term only follows as the wheels slow down. The drive ceiling is not involved in the start. The plateau at 0.39 m/s is the weakly stable speed mode at gain 34 % (loop gain 0.81 on wheel speed): the gain reduction itself is what made these falls (measured margins in the last bullet).
- Run 0003 (gain 100 %), end of the 5.2 s: from a 15.8 deg lean the output saturated at +1.0 for 0.24 s (rows 594-617), wheel speed reached 0.46 m/s (71 % of `vmax`, past `v_cmd_max`), and at that speed the velocity term is +1.70, which keeps the output at +1.0 after the lean has crossed zero (rows 611-617: lean +0.4 to -3.7 deg). The robot then swings backward (-5 to -15 deg, -80 to -150 deg/s), the output goes +1.0 to -1.0 in 0.2 s and stays at -1.0 from row 637 to the fall (0.47 s): wheel speed -0.07 to -0.65 m/s. The 200 deg/s backward pitch is rows 679-680: lean -25 to -27 deg, speed -0.59 to -0.60 m/s (91-93 % of `vmax`), the drive has under 10 % of its stall torque left and the velocity term (-2.2) alone is more than twice the saturation: that end is the speed ceiling plus saturation windup, entered by the velocity term of K holding the output saturated through the lean reversal.
- Both effects exist; in the 0.39 m/s case the drive ceiling is not the cause. Fit of the replay (`BALA_SIM_REPLAY`, run with falls, so biased): run 0003 `t_stall` 0.1175 (shipped 0.20), `dz` 0.0025, delay 3.1 ms; run 0001 `t_stall` 0.1200, `dz` 0.0600, delay 1.2 ms. Both fits ask for a motor about 40 % weaker than the model, the fitted delay is small; the 0.08-0.1 s lag between `u` and lean seen in 0003 is the plant's, not a transport delay. Nothing was changed in the controller: replaying a run that stood (not available yet) is needed before adopting a fitted model or a lower K, and the shipped K should be re-solved for a weaker motor only with such a fit.
- Margin of the shipped K on the fitted model (`BALA_MARGIN="0.1175 0.0025 3" tests/host/test_bala_sim`: `t_stall` 0.1175, `dz` 0.0025, command delay 3 ms; 30 s stand from 5 and from 10 deg; "holds" = armed, no fall, no fault, lean under 5 deg after 3 s). The shipped K holds at gain 1.0 (lean after 3 s 0.35 deg max) and at 0.34 (0.14 deg). Gain margin: K scaled by 0.2, 0.34, 0.5, 0.7, 1.2, 1.5, 2.0 and 3.0 all hold (0.14-0.43 deg), so the margin spans at least x0.2 to x3.0 around the shipped K (the 0.2 floor is the lowest tried; no fall found). Delay margin, added command delay on top of the 3 ms: at gain 1.0 it holds to +40 ms (4.23 deg, total 43 ms) and falls at +50 ms (total 53 ms: 7.9 deg, diverging; +70 ms falls over); at gain 0.34 it holds to +30 ms (3.14 deg, total 33 ms) and falls at +40 ms (total 43 ms). So on the fitted model the loop is stable, and the model does not reproduce the 1.72 Hz divergence of run 0003: that run needs an effective lag of about 50 ms or more that the fit (3.1 ms) does not see, i.e. the fit and the model leave something out (the recorded `u` to lean lag of 0.08-0.1 s). The margin figures are the simulator's, not a guarantee on the robot.
- Orchestrator cross-correlation on run 0003 (RUN segment): the gyro rate and d(lean)/dt agree at 0 ms (the estimator adds no lag); the command `u` lags the lean by ~70 ms and the rate by ~220 ms, although `u = -K x` should be instantaneous and the rate term should lead; the wheel speed follows `u` ~80 ms later (drive/base). Together ~150 ms ≈ 90° at 1.72 Hz. Check first whether something between the state and `u` (the `ramp` 0.25 limit, a filter, the dead-zone path, the order of the computation in the 10 ms loop) delays or rate-limits the command, and whether the rate gain actually applied matches K[1]; then the drive delay in the sim fit.

## Round 3 (owner approved 2026-12-22): the drive lag
Read-only analysis of run 0003 (orchestrator agent): the logged `u` equals -K·x exactly (r 0.999998, lag 0, same tick as the IMU read, `bala_run.c:243-343`); its 70 ms lag behind the lean comes from K's large velocity term (0.976 amplitude, −95°) cancelling the rate lead, not from a filter. The wheels follow `u` by ~80-90 ms (v_enc vs u r 0.986 at 90 ms), and `bala_model.c` (77,79) has no such drive lag. Software lags found: speed low-pass 15 Hz (`bala_est.h:24`, ~10-20 ms on the largest term), gyro DLPF 92 Hz (~4 ms), dead-zone lift tau 19.5 ms (c only).
Do, in order, with no motors and no board:
1. Identify the drive from the recordings (0001, 0003: `_tmp/br/bala-rec-0001.log`, `bala-rec-0003.log`): u → wheel speed as first-order lag + dead time (and dead zone), report the fitted values and fit quality per recording.
2. Put that drive model in `bala_model` / the simulator. **Gate:** the simulator with the shipped gains must reproduce the recorded behaviour of run 0003 (a growing oscillation near 1.7 Hz, within ±0.2 Hz, falling within ~10 s). If it does not, stop and report: the hypothesis is wrong.
3. Only if the gate passes: re-solve K on the augmented model (and raise `BALA_SPEED_FC_HZ` if the sim shows it helps); show the new gains hold in the sim across the fitted drive's uncertainty (±30 % on the lag) and with the recorded noise. Report the predicted margin.
Any owner run comes only after step 3 passes; the orchestrator decides that, not the cycle.

## Builder notes after round 3

Result: the gate passes narrowly and on one of the two candidate drives only. The evidence conflicts, so no gain, model value or controller constant was changed. Work is in `tests/host/test_bala_sim.c` (replay fit with a drive lag, wheel-only drive fit, the `gate`, `grid`, `robust` and `check` modes, a plant lag `drv_lag_ms`), `tests/host/test_bala_run.c` and `docs/dev/bala-recordings.md`. `bala_model` is unchanged: the lag lives in the simulator's plant only, so the M5 exec pool is untouched.

**Step 1, identification** (wheel speed = the estimator's wheel speed against the chassis, its 15 Hz low-pass modelled; lag = first-order lag after the dead zone; delay = dead time on top of the one-period sample-and-hold). Two fits, and they disagree:
- Wheel-only fit (lean and rate from the recording, only the wheel speed integrated over 0.5 s windows): run 0003 motor 0.42 N m, dead zone 0.07, lag 0, delay 0, wheel R2 0.971 (shipped model 0.815); run 0001 motor 0.44, dead zone 0.055, lag 0, delay 0, R2 0.828 (shipped 0.580). A lag only worsens it: run 0003 R2 0.971 / 0.919 / 0.806 / 0.683 / 0.573 at 0 / 25 / 50 / 75 / 100 ms. These fitted drives predict the lean badly (lean R2 -1.4 on run 0003).
- Lean fit (80 ms windows from the recorded state, lean and wheel speed at the end): run 0003 motor 0.14, dead zone 0, lag 0, delay 5 ms, lean R2 0.878 (shipped 0.552); run 0001 motor 0.135, dead zone 0.05, lag 0, delay 0. It fits the lean better and costs wheel speed: on run 0003 the wheel-speed R2 is 0.813 against 0.908 for the shipped model (rms 0.096 against 0.067 m/s). Neither fit finds a lag by itself; both runs fell, which biases both.

**Step 2, gate.** Shipped gains, released from 0.5 deg, 20 s, recorded noise, three seeds per cell. Fall counted at 27 deg, the lean from which run 0003 was lost (a saturated drive and 200 deg/s backward pitch at 25-27 deg; a bounded 30-36 deg swing is a robot that has fallen, and the controller's own limit is 40 deg, which is reported next to it as t40 and which is reached later). Frequency measured on the growing phase only: the swings from 2 deg up to the first one past 20 deg, so saturated swings do not pull it down. Reproduction = 27 deg within 10 s, growth of the swing by at least x2, and 1.7 +- 0.2 Hz (1.5 to 1.9). Run: `tests/host/test_bala_sim grid 0.5` (9 lags 0-150 ms x dead time 0, 5, 10 ms, three drives). `-` is never; "Hz" is 0.00 where fewer than three swings fit the phase (fast growth or no growth).

| drive | lag / dead time (ms) | t27 / t40 (s) | growing-phase Hz, growth | reproduces |
| --- | --- | --- | --- | --- |
| wheel fit (0.42, dz 0.07) | every lag 0-150, dead time 0-10 | never | none or bounded 2.5-3.9 Hz, no growth | 0/81 runs |
| lean fit (0.14, dz 0) | 0-50 / any | never | none or bounded 2.6-3.6 Hz | 0 |
| lean fit | 75 / 10 | never | 1.61, x1.8-1.9 | 0 (slow growth) |
| lean fit | 90 / 0 | never (20 s) | 1.61, x1.5-1.7 | 0 |
| lean fit | **90 / 5** | 4.5-5.6 / never in 20 s | **1.52, x2.0-2.2** | **2/3** (the run, but at the low edge of 1.7 +- 0.2) |
| lean fit | 95 / 5 (`gate`, seed 1) | 2.5 / 6.3 | 1.43, x1.9 | 0 (0.07 Hz too low) |
| lean fit | 100 / 0 | 4.3-4.7 / never | 1.47, x2.1-2.3 | 0 (0.03 Hz too low) |
| lean fit | 100 / 5, 110 / 0 | 1.8-2.3 / 2.8-3.0 | 1.43-1.47 | 0 (frequency or growth) |
| lean fit | 100 / 10, 110 / 5-10, 120-150 | 0.6-1.7 / 1.0-1.8 | not measurable | 0 (falls in 1-2 s: far faster than run 0003, 5.2 s) |
| shipped motor (0.20, dz 0.12) | 0-90 / 0-10 | never | bounded 1.9-3.1 Hz | 0 |
| shipped motor | 100-110 / 0-10 | never (20 s) | 1.56-2.08 Hz, x1.0-3.2 | 0 |
| shipped motor | **120 / 10** | 4.5 / never | **1.52, x2.6-3.1** | **3/3** (shipped motor, not a fit) |
| shipped motor | 150 / 0-10 | 1.7-4.5 / 2.1-13.5 | 1.32-1.35 | 0 (too slow) |

Run 0003 itself: 1.72 Hz, 0.1 to 18.7 deg in 5.2 s, lost at about 27 deg. Two checks it does not pass: the strict frequency is only met at its lower edge (1.52 Hz) and a lag of about 90-100 ms is imposed, not fitted: both fits find 0 ms.

**Gate verdict.** Conflict, narrow pass. The tilt fit's motor (0.14) plus a 90-100 ms drive lag and 5 ms dead time reproduces the run's growth, falls in 4.5-5.6 s and oscillates at 1.43-1.52 Hz, 0.2-0.3 Hz under the recording; the shipped motor with 120 ms and 10 ms does it too. The wheel-speed fit refuses any lag (R2 falls from 0.971 to 0.57 at 100 ms) and its strong motor never oscillates in the sim. A lag of 90-100 ms is also what the recording's u-to-wheel cross-correlation (80-90 ms) suggests, but it is not in the wheel-speed model, so either the wheel fit or the drive structure (torque reaching the body, the inertia split) is wrong. This cannot be settled without the robot.

**Step 3, gains.** Run because one drive passes, with the condition that a new K must hold on both drives. `tests/host/test_bala_sim robust` searches the LQR weights (K solved by `bala_model_gains` from the same model, so the gain structure and the code size do not change) on 19 plants: the lean fit with lag 63-117 ms (90 +- 30 %) and dead time 0, 5, 10 ms, and the wheel fit with lag 0 and 30 ms and dead time 0, 5 ms; 20 s from 5 deg, recorded noise; holds when the lean stays under 5 deg after 3 s. The shipped K holds 5/19 (1/15 on the lean fit, 4/4 wheel fit). The best of 1500 candidates, weights Q = diag(29.29, 1.062, 135.6, 9.247, 0), R = 30.77, K = { -0.634, -3.945, -3.358, -0.394, 0.543 }, holds 19/19 (worst lean 5.0 deg) and on a wider check (lag 55-125 ms, dead time 0-15 ms, 5 and 10 deg, two seeds, 136 runs) 120/136, worst 8.5 deg without a fall, against 36/136 for the shipped K (`check`). **It is not adopted:** it breaks scenarios the shipped K passes and that this round may not relax. S2 corners with a stronger motor (gain x1.3, light body, dead zone x0.5) fall into a limit cycle of 12-21 deg (the shipped K stays under 2 deg), the wheel-fit drive (0.42) is at 4.5 deg after 3 s against the 3 deg check, and the remote scenario S10 moves out of its speed bounds. A search constrained to pass those scenarios (2500 candidates over the five weights, 24 S2 corners from three leans and the two fitted drives as filter) found nothing with 12 or more of the 19 plants; interpolating the weights between the shipped and the lag-robust set trades one for the other (40 % of the way: 1 nominal failure, 58/136; 60 %: 3 failures, 79/136). `BALA_SPEED_FC_HZ` was not changed: with no new K there was nothing to compare it with.

So the lag robustness costs robustness to a strong motor in this five-state structure. The next step is the owner's: a run on the robot (or a faster drive identification) decides whether the drive is weak with a lag (the lean fit) or strong without one (the wheel fit); a K for the lag drive that also passes the strong-motor corners would need the lag as a sixth state (more solver code on the M5 exec pool, which is nearly full) or a change of the S2 bounds, neither done here. All figures are the simulator's predictions, not a measurement of the robot.

**Fixes of the review.** The gate tool measured the frequency over the whole run and counted a fall only at 60 deg or FALLEN: it now reports the growing phase and the 27 and 40 deg times. `test_bala_run.c` polls for RUN with a bounded 10 s deadline instead of one fixed 1.7 s sleep (`wait_for_run`). `test_bala_sim` takes a relative replay path (any argument other than `gate`, `grid`, `robust`, `check`).

Tests added: `test_gate_measures_the_growing_phase_and_counts_a_fall_at_27_deg` (frequency of the growing phase, the reproduction rule, a 27 deg time on the 95 ms plant) and `test_round3_fitted_drive_stands_and_the_lag_is_in_the_plant` (fitted drives stand; a 120 ms plant lag raises the lean after 3 s from 0.26 to 6.9 deg).

## Round 4 (owner approved 2026-12-22): fit the whole plant, not the drive alone
Round 3 found no drive lag (wheel fit best at 0 ms) and a factor-3 conflict: the wheel motion needs a 0.42 N m motor, the chassis tilt a 0.14 N m one. One motor cannot be both, so the body model is wrong. Do, with no motors and no board:
1. Fit jointly on recordings 0001 and 0003 (`_tmp/br/bala-rec-0001.log`, `bala-rec-0003.log`): centre-of-mass height, body inertia about the axle, body mass, wheel inertia, motor torque constant, back-EMF/viscous term and dead zone (drive lag and dead time free too, expected ~0). One parameter set must explain wheel speed AND lean AND rate on both runs. Report each parameter with its uncertainty, the per-signal fit quality, and how far each lies from `bala_model.c`'s shipped values. Physical bounds: the measured mass and dimensions of the robot where the code or docs record them.
2. **Gate:** with that model and the shipped K, the simulator reproduces run 0003 (growing oscillation at 1.7 ± 0.2 Hz, loss within ~10 s) without any imposed lag. If no physical parameter set does, stop and report: say which signal cannot be fitted.
3. Only if the gate passes: re-solve K on the fitted model; it must hold across the parameter uncertainty and keep the existing acceptance scenarios (S2, S10…) or the change of a scenario bound must be argued from the fitted model. Report the predicted margin.
No owner run is asked by the cycle.

## Builder notes after round 4

Result: **the gate is not passed by the fitted model, so step 3 was not done.** No gain, no value of `bala_model.c` and no controller constant was changed; the shipped K is untouched. Work is in `tests/host/test_bala_sim.c` (a `joint` mode, with `region`) and `docs/dev/bala-recordings.md`. All figures are simulator predictions on the two recordings, not measurements of the robot.

**Tool.** `tests/host/test_bala_sim joint <rec-a> <rec-b> [starts] [evals]` fits ten plant parameters and an encoder scale (11) to both recordings at once, by Nelder-Mead on the physical box (5 seeded starts, then two refinements at finer windows), then fits each run alone from the joint optimum, computes a Gauss-Newton uncertainty, prints per-signal R2 and rms of the fitted and the shipped model for each run, and runs the shipped controller on the fitted plant (3 leans x 3 seeds, no imposed lag). Four signals per run: lean, tilt rate and wheel speed after 80 ms windows started from the recorded state with the recorded commands, and the wheel speed over 0.5 s driven by the recorded lean and rate. Cost per signal = squared error over the squared change it must predict (R2 = 1 - cost); 8 terms, 0 perfect. `joint ... p <11 values>` only evaluates one set; `joint ... region <tol> <iters>` walks the parameter sets whose data cost is within `tol` of the best and keeps the one whose closed loop is nearest to run 0003.

**Parameters** (physical box in the middle column; shipped = `bala_model_default`; "alone" = fitted to that run only; sigma = Gauss-Newton, windows taken as independent, so optimistic; conditioning of J'J 3.7e-6):

| parameter | joint fit | sigma | box | shipped | 0001 alone | 0003 alone |
| --- | --- | --- | --- | --- | --- | --- |
| m_body (kg) | 0.303 | 25.6 | 0.15-0.60 | 0.30 | 0.338 | 0.465 |
| l_com (m) | 0.020 | 1.49 | 0.02-0.12 | 0.06 | 0.020 | 0.047 |
| k_gyr (m), i_body = m k^2 | 0.070 | 2.39 | 0.015-0.07 | 0.040 | 0.070 | 0.054 |
| i_wheels (kg m2) | 0.00030 | 0.021 | 0.0003-0.008 | 0.0020 | 0.00030 | 0.00066 |
| t_stall (N m) | 0.083 | 1.21 | 0.05-0.60 | 0.20 | 0.095 | 0.254 |
| w_noload (rad/s) | 12.9 | 0.60 | 8-40 | 20 | 14.8 | 10.9 |
| dead zone | 0.041 | 0.0027 | 0-0.2 | 0.12 | 0.074 | 0.003 |
| drive lag (ms) | 0.05 | 2635 | 0-150 | 0 | 0.04 | 0.09 |
| dead time (ms) | 0.5 | 49 | 0-30 | 0 | 0.5 | 29.5 |
| lean offset (deg) | -3.9 | 0.19 | -6..6 | 0 | -3.9 | -1.6 |
| encoder scale | 1.60 | 0.07 | 0.6-1.6 | 1 | 1.60 | 1.55 |

Reading: the data do not determine the plant. Six parameters sit at a bound or move between 0.5x and 3x from one run to the other (t_stall 0.095 against 0.254, dead zone 0.074 against 0.003, dead time 0.5 against 29.5 ms), and the sigmas of m_body, l_com, k_gyr, i_wheels, t_stall are larger than their boxes. A synthetic check with the same procedure (`test_joint_fit_beats_the_shipped_model_on_a_known_plant`: a recording made on a plant with t_stall 0.12, m_body 0.24) predicts every signal well (R2 0.84 / 0.91 / 0.87 / 0.78) but returns t_stall 0.21 and m_body 0.60: a closed-loop recording, where `u` is -K x, fixes combinations of the parameters, not the parameters. What both runs agree on: no lag (0.04-0.09 ms, 0 expected confirmed), dead time under 1 ms on the long run, a dead zone well under the shipped 0.12 (0.003-0.074), a motor weaker than the shipped 0.20 N m on the long run (0.08-0.10) and a sensor lean offset of 1.6-3.9 deg. Distances from the shipped values of the joint fit: m_body +1 %, l_com -67 %, k_gyr +75 %, i_wheels -85 %, t_stall -59 %, w_noload -36 %, dz -66 %. The model comments record only the Core's 0.15 kg and the 65 mm wheels; no robot mass or height is recorded in the tree, so the box is the plausible stack, not a measurement.

**Fit quality** (R2 against the change to predict; rms in deg, deg/s, m/s, m/s; shipped model in brackets). Cost 1.58 against 7.8 for the shipped model (stride 8).

| run, signal | joint fit | shipped |
| --- | --- | --- |
| 0001 lean | 0.805, 1.16 deg | 0.133, 2.45 |
| 0001 rate | 0.399, 24.8 deg/s | -2.267, 57.9 |
| 0001 wheel 80 ms | 0.832, 0.034 | 0.664, 0.047 |
| 0001 wheel 0.5 s | 0.838, 0.042 | 0.580, 0.068 |
| 0003 lean | 0.902, 2.10 deg | 0.552, 4.50 |
| 0003 rate | 0.722, 43.4 deg/s | -1.189, 121.7 |
| 0003 wheel 80 ms | 0.941, 0.054 | 0.908, 0.067 |
| 0003 wheel 0.5 s | 0.970, 0.047 | 0.815, 0.116 |

One set now explains wheel speed (0.84-0.97) and lean (0.81-0.90) on both runs, which the round-3 fits could not (motor 0.42 against 0.14 N m): the extra freedom closes the conflict. **The tilt rate is the signal that cannot be fitted**: R2 0.40 on run 0001 and 0.72 on run 0003 (rms 25 and 43 deg/s), well below every other signal, in every set tried, including the two runs fitted alone. A free regression of the tilt acceleration on lean, wheel speed, command and rate (no model; the `JOINT free regression` line of `joint`, figures to be read from a rerun on the recordings, the 0.33 (0001) and 0.70 (0003) of the first analysis having had no code behind them) explains only part of it, so what the plant does to the tilt rate is not in the recorded signals (gyro and vibration noise differentiated, an unmodelled torque, or the estimator's rate).

**Gate** (shipped K, fitted plant, no imposed lag beyond the fitted 0.05 ms and 0.5 ms, 20 s, recorded noise, `lean0` 0.5, 2 and 5 deg, three seeds each):

| plant | data cost | result |
| --- | --- | --- |
| joint fit | best, 1.58 | 0/9. Bounded growing oscillation at 1.43 Hz, growth x1.2-1.8, peaks 15 deg; 27 deg never reached |
| nearest within 10 % of the best cost | 1.7 | 0/9. 1.47-1.52 Hz, x1.8-2.3, 22 deg |
| nearest within 30 % | 2.05 | 2/9. 27.0-27.3 deg touched, 1.47-1.52 Hz, one seed falls in 2.1 s and its twin not at all |
| nearest within 60 % | 2.5 | 8/9 at 1.52-1.56 Hz, t27 1.6-2.7 s, but only with a dead time of 28 ms (fitted 0.5), `enc` and `i_wheels` at their bounds, wheel speed on run 0003 R2 0.84 against 0.91 for the shipped model |
| nearest within 100 % | 3.2 | 3/9 at 1.52 Hz, t27 5.2 s, dead time 6 ms, lag 30 ms, run 0003 wheel speed R2 0.68 |

Run 0003 is 1.72 Hz, lost at 27 deg after 5.2 s. **Verdict: the gate is not passed.** The data-preferred plant oscillates at 1.43 Hz and never leaves 15 deg; every plant that oscillates within the criterion does so at 1.47-1.56 Hz (the lower edge of 1.7 +- 0.2, never nearer), only when the data cost is 60 % or more above the best, and by giving up wheel speed on run 0003 and using a dead time the fit does not find. The frequency of the recorded run (1.72 Hz) is not reached by any parameter set of the physical box that the recordings accept; the missing phase lag is not in the plant model, the drive, the dead time or the body inertia, as fitted. I did not relax the criterion and did not adopt the 60 % set as the model. No K was re-solved: the condition of step 3 (the gate passes) is not met, and K derived on a plant that the data leave this loose would be tuned to its corner, as the round-3 K was to its lag.

What would settle it, off the host: a recording with an excitation that is not the feedback (an open-loop command pulse, or a push, on the robot held in the stand and on the ground), which separates the plant from `u = -K x`; or a log of the raw gyro and of the PWM at 1 kHz, to decide whether the tilt-rate residual is noise or a torque; a measured mass, wheel inertia and centre-of-mass height of the robot would pin the box.

Tests added: `test_joint_parameter_box_is_physical_and_round_trips`, `test_joint_covariance_inverse_is_exact`, `test_joint_gate_runs_the_fitted_plant`, `test_joint_fit_beats_the_shipped_model_on_a_known_plant`, `test_joint_gate_distance_and_region_search` (all in `tests/host/test_bala_sim.c`, all on data they build themselves; the recordings are only read by the `joint` mode run by hand).

## Orchestrator run of the joint fit on the real recordings (2026-12-23)
Command: `tests/host/test_bala_sim joint …/bala-rec-0001.log …/bala-rec-0003.log 1 50` (the cycle could not read the recordings). Output:
```
JOINT start 0: coarse cost 2.3991
JOINT refine 0: cost 1.8731
JOINT refine 1: cost 1.8182
JOINT fitted: 0.310127 0.114799 0.0695513 0.00107484 0.268362 17.8402 0.0704937 2.14337 4.18067 -2.71106 1.19201
JOINT separate fit of 0001
JOINT separate fit of 0003
JOINT parameters (sigma: Gauss-Newton, windows taken as independent; conditioning 1.70e-09)
JOINT m_body    kg     fitted    0.31013 +-  43.00860 | shipped   0.30000 (  +3.4 %) | bounds 0.15..0.6 | 0001 only 0.29086 0003 only 0.31359
JOINT l_com     m      fitted    0.11480 +-  13.94749 | shipped   0.06000 ( +91.3 %) | bounds 0.02..0.12 | 0001 only 0.11770 0003 only 0.11156
JOINT k_gyr     m      fitted    0.06955 +-   7.28998 | shipped   0.04000 ( +73.9 %) | bounds 0.015..0.07 | 0001 only 0.06923 0003 only 0.06763
JOINT i_wheels  kg m2  fitted    0.00107 +-   0.02273 | shipped   0.00200 ( -46.3 %) | bounds 0.0003..0.008 | 0001 only 0.00117 0003 only 0.00105
JOINT t_stall   N m    fitted    0.26836 +-   5.13785 | shipped   0.20000 ( +34.2 %) | bounds 0.05..0.6 | 0001 only 0.27078 0003 only 0.27791
JOINT w_noload  rad/s  fitted   17.84025 +-   1.20994 | shipped  20.00000 ( -10.8 %) | bounds 8..40 | 0001 only 19.71748 0003 only 15.67474
JOINT dz               fitted    0.07049 +-   0.00227 | shipped   0.12000 ( -41.3 %) | bounds 0..0.2 | 0001 only 0.08853 0003 only 0.06843
JOINT lag       ms     fitted    2.14337 +-   1.21672 | shipped   0.00000 (  +0.0 %) | bounds 0..150 | 0001 only 1.86201 0003 only 5.05952
JOINT delay     ms     fitted    4.18067 +- 4808.01808 | shipped   0.00000 (  +0.0 %) | bounds 0..30 | 0001 only 2.45094 0003 only 4.85919
JOINT lean0     deg    fitted   -2.71106 +-   0.09350 | shipped   0.00000 (  +0.0 %) | bounds -6..6 | 0001 only -3.18719 0003 only -2.33522
JOINT enc              fitted    1.19201 +-   0.08090 | shipped   1.00000 ( +19.2 %) | bounds 0.6..1.6 | 0001 only 1.25383 0003 only 1.17781
JOINT derived: i_body 0.00150 kg m2 (shipped 0.00048), i about the axle 0.00559 kg m2 (shipped 0.00156), m_total 0.370 kg, wheel-speed ceiling 0.580 m/s
JOINT quality 0001 lean                 fitted R2  0.765 rms 1.2775 | shipped R2  0.133 rms 2.4538 (deg, 5649 points)
JOINT quality 0001 rate                 fitted R2  0.264 rms 27.4859 | shipped R2 -2.267 rms 57.9141 (deg/s, 5649 points)
JOINT quality 0001 wheel speed, 80 ms   fitted R2  0.809 rms 0.0357 | shipped R2  0.664 rms 0.0474 (m/s, 5649 points)
JOINT quality 0001 wheel speed, 0.5 s   fitted R2  0.849 rms 0.0406 | shipped R2  0.580 rms 0.0676 (m/s, 11000 points)
JOINT free regression 0001: tilt acceleration on lean, wheel speed, command, rate, constant: R2 0.256
JOINT quality 0003 lean                 fitted R2  0.896 rms 2.1626 | shipped R2  0.552 rms 4.4958 (deg, 488 points)
JOINT quality 0003 rate                 fitted R2  0.706 rms 44.6366 | shipped R2 -1.189 rms 121.7094 (deg/s, 488 points)
JOINT quality 0003 wheel speed, 80 ms   fitted R2  0.927 rms 0.0597 | shipped R2  0.908 rms 0.0671 (m/s, 488 points)
JOINT quality 0003 wheel speed, 0.5 s   fitted R2  0.959 rms 0.0544 | shipped R2  0.815 rms 0.1161 (m/s, 900 points)
JOINT free regression 0003: tilt acceleration on lean, wheel speed, command, rate, constant: R2 0.579
JOINT gate lean0 0.5 seed 0: armed=1 t27=0.00 t40=0.00 (0 = never) growing-phase 1.43 Hz growth x1.5 max lean 22.9 deg: no
JOINT gate lean0 0.5 seed 1: armed=1 t27=0.00 t40=0.00 (0 = never) growing-phase 1.43 Hz growth x1.6 max lean 22.9 deg: no
JOINT gate lean0 0.5 seed 2: armed=1 t27=0.00 t40=0.00 (0 = never) growing-phase 1.43 Hz growth x1.6 max lean 23.1 deg: no
JOINT gate lean0 2.0 seed 0: armed=1 t27=0.00 t40=0.00 (0 = never) growing-phase 1.43 Hz growth x1.5 max lean 22.8 deg: no
JOINT gate lean0 2.0 seed 1: armed=1 t27=0.00 t40=0.00 (0 = never) growing-phase 1.43 Hz growth x1.7 max lean 22.9 deg: no
JOINT gate lean0 2.0 seed 2: armed=1 t27=0.00 t40=0.00 (0 = never) growing-phase 1.43 Hz growth x1.7 max lean 23.0 deg: no
JOINT gate lean0 5.0 seed 0: armed=1 t27=0.00 t40=0.00 (0 = never) growing-phase 1.39 Hz growth x1.4 max lean 22.9 deg: no
JOINT gate lean0 5.0 seed 1: armed=1 t27=0.00 t40=0.00 (0 = never) growing-phase 1.39 Hz growth x1.4 max lean 22.9 deg: no
JOINT gate lean0 5.0 seed 2: armed=1 t27=0.00 t40=0.00 (0 = never) growing-phase 1.39 Hz growth x1.4 max lean 22.9 deg: no
JOINT gate: 0/9 runs reproduce run 0003 (27 deg within 10 s, growth x2, 1.5-1.9 Hz) with the fitted plant and the shipped K
```
Reading: the gate fails (0/9); the data-preferred plant oscillates at 1.39-1.43 Hz and peaks at ~23 deg (not 15 as the builder notes said), never 27. Both runs, fitted alone, agree on l_com 0.112-0.118 m (shipped 0.06) and k_gyr ~0.068 m (shipped 0.04): body inertia about the axle ~3.6x the model. These sit near their upper bounds and the Gauss-Newton sigmas are meaningless (conditioning 1.7e-9), so they are a lead to measure, not a result.

## Round 5 (orchestrator, 2026-12-23): rotor inertia in the wrong place, and a fall analysis. Host only.
Corrects round 4: a second analysis does not support the 0.115 m centre of mass. The torque-free equation applied to run 0003 gives a contact length of ~0.09 m, against 0.176 for the shipped model and 0.235 for the joint fit. The body is unmeasured; treat neither 0.06 nor 0.115 m as established.
Structural error, read in the code: `bala_model.h:32` says `i_wheels` includes "the gearbox's reflected rotor inertia", but `bala_model.c:42` (and `test_bala_sim.c:104`) puts all of it in `a = m_wheels + i_wheels/r² + m_body`, i.e. on the wheel's rotation over the ground. Reflected rotor inertia acts on the rotation of the wheel relative to the body, so it belongs in the body equation and in the coupling term too.
The two recordings and the analysis scripts are readable inside this worktree, ignored by git: `.harness/rec/bala-rec-0001.log`, `.harness/rec/bala-rec-0003.log`, `.harness/rec/bala-meas/*.py`. No test may read them; only modes run by hand.
1. Derive the equations with two separate terms, wheel inertia and reflected rotor inertia; put the derivation in `docs/dev/` in product terms. Correct the simulator, and add the term to `bala_model` with a default that leaves the shipped K byte-identical. Tests: energy conservation with no torque and no friction; the old equations recovered when the rotor term is 0.
2. Rerun the joint fit on both recordings with the rotor inertia free, and the gate of round 4 unchanged (shipped K, 1.7 ± 0.2 Hz, 27 deg within 10 s, no imposed lag). Report the figures from the real recordings, and which parameters stay undetermined. Report a failure as plainly as a pass.
3. Add a hand-run `falls` mode that takes a motors-off recording holding several falls plus the static moment m·l (kg·m) and the total mass, and returns the body inertia about the axle with its uncertainty, from the contact-moment equation `(L + r cosθ) ω' + (cosθ + κ) v' = g sin(θ − θ0)`. It must use only rows with motors off, before floor contact, and with the rate column not clipped (±327.67 deg/s). Test on synthetic falls with gyro noise, gear friction and an imperfect release; state the error found.
4. Propose and adopt NO new gains in this round, whatever the gate says: the body has to be measured first. No board, no motor, no owner action.

## Builder notes after round 5

Result: the rotor inertia is in the equations and the simulator and the tools are in; **the gate is not passed with it free** (0/9), and the fall tool finds **no usable fall in the two recordings**. No gain, no controller constant and no shipped model value changed; `bala_model_default()` has `i_rotor = 0`, the float expressions of the linear model reduce to the old ones, and the shipped K is the same.

**1. Equations.** Derived in `docs/dev/bala-model.md`: the rotor's kinetic energy is (1/2) I_r (x'/r - theta')^2, so the mass matrix gets I_r/r^2 on the wheel term, I_r on the body term and -I_r/r on the coupling (the gravity term keeps m l). `bala_model_t.i_rotor` (new field, default 0), `bala_model_linear` and the simulator's `plant_step` use it; `i_wheels` is now the wheels alone when `i_rotor` is set. Tests: `test_rotor_inertia_conserves_energy_with_no_torque_and_no_friction` (1.5 s of swing: drift 6.6e-6 J with the rotor term, 0.29 J when the energy is computed without it), `test_rotor_zero_recovers_the_old_equations` (the linear model equals the old float expressions with `==`, the plant equals the old closed form at 40 states), `test_rotor_linear_model_is_the_linearisation_of_the_plant` (finite differences of the nonlinear plant against `bala_model_linear` with a rotor).

**2. Joint fit, rotor free** (`joint` has 12 parameters now: `i_rotor` last, 0 to 0.008 kg m2; `i_wheels` lower bound lowered to 3e-5, the wheels alone). `tests/host/test_bala_sim joint .harness/rec/bala-rec-0001.log .harness/rec/bala-rec-0003.log 3 1500`, gate of round 4 unchanged:
- cost 1.576 (round 4: 1.58 and the orchestrator's 1.82 at 50 evaluations): **no better data fit**. R2 0001: lean 0.810, rate 0.418, wheel 80 ms 0.830, wheel 0.5 s 0.821; 0003: 0.902, 0.725, 0.941, 0.968.
- parameters: m_body 0.498 (box 0.15-0.6), l_com 0.020 (AT BOUND), k_gyr 0.070 (AT BOUND), i_wheels 0.00052, **i_rotor 0.0020 +- 0.0196 (alone: 0001 0.00021, 0003 0.00027)**, t_stall 0.488, w_noload 12.7, dz 0.032, lag 0.13 ms, dead time 0, lean offset -4.0 deg, encoder scale 1.597 (AT BOUND). Conditioning of J'J 4.5e-7.
- **undetermined**: m_body (0.22 vs 0.39 fitted alone), l_com (0.020 vs 0.028), k_gyr (0.070 vs 0.038), i_wheels (0.00015 vs 0.00003), t_stall (0.099 vs 0.192), dz (0.066 vs 0.004), lag and dead time (0.5 vs 15 ms), and i_rotor itself (sigma ten times the value, 0.0002 alone against 0.0020 jointly). Both runs agree only on: no lag in the joint set, a lean offset of -1.4 to -4 deg, a no-load speed 11-15 rad/s, an encoder scale at its upper bound (the wheel speed the model predicts is 1.5-1.6 times the encoder's).
- gate, shipped K, no imposed lag, 3 leans x 3 seeds: **0/9**. 1.43 Hz growing phase, growth x1.2-1.8, peak 14.2-14.5 deg, 27 deg never reached (run 0003: 1.72 Hz, lost at 27 deg after 5.2 s). The data-preferred plant has a weaker oscillation than round 4's (peak 23 deg). Giving the rotor its own place did not bring the frequency to the recording's: the missing phase lag is not found by this change. I did not run `region`.

**3. `falls` mode** (`tests/host/test_bala_sim falls <recording>... <m_l> <mass>`): the equation `(L + r cos th) w' + (cos th + kappa) v' = g sin(th - th0)` integrated over windows of six rows (no differentiation), rows with the motors off (commands zero, mode not RUN), three rows after the motors went off, before the rate stops growing, and unclipped (|raw| >= 32767 dropped with two rows each side). `th0` found on a 0.05 deg grid; L (and optionally kappa) linear at each offset; the uncertainty includes the offset's and the neighbouring windows' correlation. Run on the two recordings with m l = 0.027, mass 0.30 (placeholders: nobody measured them): **5 falls with the motors off, 0 usable windows** (4 of them clip at 327.68 deg/s within 7 rows of the release at 40 deg, the fifth ends after one row). The recordings hold no usable fall; a release by hand from 10-20 degrees is needed. Synthetic falls (10 falls from 6 to 18 degrees, plant with a 0.0015 kg m2 rotor, gyro noise 1 deg/s, encoder noise 4 mm/s, Coulomb friction 0.010 N m, a release torque of 0.04 N m dying over 40 ms, sensor offset 2 deg, a floor at 62 deg, rate clipped at 327.67): true L 0.1178 m, 33 windows. **Error with the rotor term given: +16.1 %** (friction alone +15 %, gyro noise alone +0.4 %, release alone +3 %; no friction and no noise: exact), offset 2.00 deg. **With the rotor ignored (kappa 0): +47 %. With kappa free: +36 %, kappa -0.58 +- 0.60 (truth -1.71)**: in a fall the wheel's acceleration follows the body's, L and kappa are nearly collinear, and the quoted uncertainty is too small. So the tool needs the rotor term from elsewhere, and a measure of the gear friction: with friction 0.010 N m against a gravity moment of 0.07-0.2 N m the answer is 15 % high. Rows after the contact change the answer (L 0.064 against 0.118 exact with them kept). Tests: `test_falls_recover_the_inertia_about_the_axle_from_synthetic_falls`, `test_falls_ignore_rows_with_the_motors_on_and_after_the_floor`.

**4.** No gain proposed or adopted. `docs/dev/bala-recordings.md` documents `falls` and the 12-value `p` form.

Tests added: test_rotor_inertia_conserves_energy_with_no_torque_and_no_friction, test_rotor_zero_recovers_the_old_equations, test_rotor_linear_model_is_the_linearisation_of_the_plant, test_falls_recover_the_inertia_about_the_axle_from_synthetic_falls, test_falls_ignore_rows_with_the_motors_on_and_after_the_floor

## Orchestrator run of round 5 on the real recordings (2026-12-23)
The builder figures above (t_stall 0.488, l_com at its lower bound) do not reproduce here: the fit has several minima of similar cost, so no single parameter set may be quoted as the robot. Command: `test_bala_sim joint <0001> <0003> 1 50`.
```
JOINT parameters (sigma: Gauss-Newton, windows taken as independent; conditioning 2.36e-09)
JOINT m_body    kg     fitted    0.34901 +-  46.34868 | shipped   0.30000 ( +16.3 %) | bounds 0.15..0.6 | 0001 only 0.34443 0003 only 0.35447
JOINT l_com     m      fitted    0.07249 +-   9.01887 | shipped   0.06000 ( +20.8 %) | bounds 0.02..0.12 | 0001 only 0.06980 0003 only 0.07351
JOINT k_gyr     m      fitted    0.06968 +-   0.36492 | shipped   0.04000 ( +74.2 %) | bounds 0.015..0.07 | 0001 only 0.06979 0003 only 0.06833
JOINT i_wheels  kg m2  fitted    0.00055 +-   0.04092 | shipped   0.00200 ( -72.7 %) | bounds 3e-05..0.008 | 0001 only 0.00048 0003 only 0.00055
JOINT t_stall   N m    fitted    0.35793 +-   3.70650 | shipped   0.20000 ( +79.0 %) | bounds 0.05..0.6 | 0001 only 0.36012 0003 only 0.38524
JOINT w_noload  rad/s  fitted   18.52947 +-   1.18684 | shipped  20.00000 (  -7.4 %) | bounds 8..40 | 0001 only 20.06667 0003 only 16.01063
JOINT dz               fitted    0.06876 +-   0.00239 | shipped   0.12000 ( -42.7 %) | bounds 0..0.2 | 0001 only 0.07568 0003 only 0.06695
JOINT lag       ms     fitted    0.30445 +-   1.42111 | shipped   0.00000 (  +0.0 %) | bounds 0..150 | 0001 only 0.81065 0003 only 2.24341
JOINT delay     ms     fitted    3.13206 +- 3817.97387 | shipped   0.00000 (  +0.0 %) | bounds 0..30 | 0001 only 3.57970 0003 only 3.60703
JOINT enc              fitted    1.15631 +-   0.07377 | shipped   1.00000 ( +15.6 %) | bounds 0.6..1.6 | 0001 only 1.21386 0003 only 1.14567
JOINT i_rotor   kg m2  fitted    0.00071 +-   0.00739 | shipped   0.00000 (  +0.0 %) | bounds 0..0.008 | 0001 only 0.00075 0003 only 0.00077
JOINT derived: i_body 0.00169 kg m2 (shipped 0.00048), i about the axle 0.00353 kg m2 (shipped 0.00156), m_total 0.409 kg, wheel-speed ceiling 0.602 m/s
JOINT quality 0001 lean                 fitted R2  0.782 rms 1.2316 | shipped R2  0.133 rms 2.4538 (deg, 5649 points)
JOINT quality 0001 rate                 fitted R2  0.306 rms 26.6846 | shipped R2 -2.267 rms 57.9141 (deg/s, 5649 points)
JOINT quality 0001 wheel speed, 80 ms   fitted R2  0.824 rms 0.0343 | shipped R2  0.664 rms 0.0474 (m/s, 5649 points)
JOINT quality 0001 wheel speed, 0.5 s   fitted R2  0.841 rms 0.0417 | shipped R2  0.580 rms 0.0676 (m/s, 11000 points)
JOINT quality 0003 lean                 fitted R2  0.898 rms 2.1458 | shipped R2  0.552 rms 4.4958 (deg, 488 points)
JOINT quality 0003 rate                 fitted R2  0.702 rms 44.9119 | shipped R2 -1.189 rms 121.7094 (deg/s, 488 points)
JOINT quality 0003 wheel speed, 80 ms   fitted R2  0.928 rms 0.0596 | shipped R2  0.908 rms 0.0671 (m/s, 488 points)
JOINT quality 0003 wheel speed, 0.5 s   fitted R2  0.959 rms 0.0544 | shipped R2  0.815 rms 0.1161 (m/s, 900 points)
JOINT gate: 0/9 runs reproduce run 0003 (27 deg within 10 s, growth x2, 1.5-1.9 Hz) with the fitted plant and the shipped K
```
- **Gate not passed, 0/9.** The fitted plant with the shipped K oscillates at 1.52 Hz (recorded 1.72), grows x1.0 to x1.6, and peaks near 11.6 deg; 27 deg is never reached. The rotor term was a real error in the equations, but it does not explain the fall.
- `falls` finds 5 releases and 0 usable windows, as reported.
- **No further fit on these two recordings.** They do not hold the missing information. Next is a measurement of the body: the static moment with a scale, then motors-off falls released by hand from 10 to 20 deg.
- Before the `falls` mode is used on a real measurement: remove the +16 % bias from gear friction, take the encoder scale into account, and print an uncertainty that includes both.

## Round 6 (owner 2026-12-23): the falls tool, without a scale. Host only.
The owner will do the falls at the bench and has no kitchen scale. The falls alone must therefore answer the one question that matters: is the body's `L = I_axle / (m·l)` near the shipped model's 0.087 m or far from it (0.157 m was the joint fit's guess)? The feasibility study (`.harness/rec/bala-meas/`, `mc2.py`) puts a guessed κ at about 10 % of error; the two hypotheses are 80 % apart.
1. `falls` takes no scale figure by default: it uses κ from the model's masses over a stated range, returns L for the low, nominal and high κ, and says in one line which hypothesis the interval excludes, or that it excludes none. The two optional arguments stay for a later weighing.
2. Remove the known bias: gear friction made the estimate 16 % high on synthetic falls. Model it (Coulomb friction between wheel and body, free in the fit within the range the spin-downs of the recordings give) or drop it from the equation used; show the remaining bias over synthetic falls at 0.005, 0.02 and 0.04 N·m, with imperfect releases (a push up to 0.3 N, starts from 5 to 20 degrees, falls all on one side, two to six falls).
3. The encoder scale is a parameter (the fit gives 1.15 to 1.6): estimate it from the same falls if they allow it, otherwise propagate its range.
4. The printed uncertainty contains κ, friction, encoder scale and the scatter between falls. A synthetic test checks that the true L lies inside the printed interval in at least 90 % of 200 random cases.
5. Rows: motors off only, before floor contact, rate not clipped (327.67 deg/s). A fall that starts too steep to give usable rows is named, with the reason, so the person can redo it at once.
6. On the board side, check that `bala --motors-off` records what this needs with the USB cable unplugged and the base's battery alone (the recording survives a power cut since round 2), and that a person can see from the screen or the LEDs that it is recording and that each fall was counted. If nothing shows it today, add the smallest sign that does (no sound). It never drives the motors.
7. Write the gesture in `docs/dev/bala-recordings.md` in five short lines for somebody who has never seen the code.
No gain changes. No board in the cycle, no owner action. Never create or remove a worktree or a clone.
