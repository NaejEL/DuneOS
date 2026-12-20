Status: APPROVED (orchestrator, owner autonomy mandate of 2026-12-20; drafted by factory-planner from the T-Embed board run)
Blocking questions: none
Priority: 2
Files scope: specs/SPEC-led-fix-01-ledbench-board-run.md, tests/board/ledstrip.yaml, apps/user/ledbench/**, apps/user/leds/**, sdk/led/**, tests/host/**, tools/dbt/tests/**, docs/**, CHANGELOG.md, ROADMAP.md, .github/workflows/ci.yml, .knowledge/**
Depends on: LED-01 (PR #266, merged at origin/main 8b3fbcb6)
Delivered when: the verifier approves, and `python3 tools/dbt.py shell script tests/board/ledstrip.yaml --usb 3-4` passes in full on the T-Embed (profile t-embed-full, SD apps deployed) with no reset. The same run on the CardPuter (`--usb 3-2`, cardputer-full) is required if that board is connected during the cycle. If it is not, the run goes into ROADMAP.md §6 "Pending board runs" under the LED-01 AC27 row.
Verified: factory-run-20261220-032302


# SPEC — LED-FIX-01: ledbench board run (bare-command lookup, task-watchdog reset in `math`)

## Context

On 2026-12-20 the LED-01 headless board run (`tests/board/ledstrip.yaml`, T-Embed, main 8b3fbcb6, profile t-embed-full) found two defects. Both are in the LED-01 deliverables (specs/SPEC-led-01-addressable-leds.md, AC27).

1. **Bare `ledbench` is not found.** Every step of the script calls `ledbench ...` as a bare command.
   - A bare command resolves only through `/bin` and `/sd/bin` (`apps/system/shell_core/shell_cmds.c:85-86`, "command not found" at `:1756`).
   - `/sd/bin` only receives apps under `apps/system/bin/` (`tools/dbt/manifest.py` `_is_bin_app`, `tools/dbt/deploy.py:82`). `ledbench` is `apps/user/ledbench`, listed in `apps_sd` of `profiles/t-embed-full/profile.yaml` and `profiles/cardputer-full/profile.yaml`, so it lands in `/sd/apps`.
   - Only `run <app>` searches `/bin`, `/sd/bin` and `/sd/apps` (`apps/system/shell_core/shell_run_path.h:16`).
   - The other board scripts for SD-resident user test apps already use `run`: `tests/board/posix-suite.yaml` (`run posixts_*`) and `tests/board/posix-05-06.yaml` (`run -b test_idle`). The bare commands in `tests/board/guition-audio.yaml` work only because `test_audio` ships in that profile's flash set.
   - With `run ledbench ...` every step passed on the T-Embed: frames=200 fps=1375.1, capped 60.4 fps, cap scale=145 est_ma=199 max_ma=200, busy EBUSY, rmt lirc0/lirc1/strip rc=0.
2. **`run ledbench math` resets the board on the task watchdog.** The klog after the reboot reads `previous reset: task watchdog — starved: IDLE0; CPU 0: 'battery_daemon' prio 2; CPU 1: 'IDLE1' prio 0`.
   - `apps/user/ledbench/ledbench.c` `bench_math()` runs 11 tight loops of `PIXEL_OPS` (102400) operations each. `bench_fx()` runs 17 effects × 1600 renders of 64 px. None of them sleeps or yields.
   - App tasks run at `DUNEOS_APP_TASK_PRIORITY` 2 (`supervisor.h:43`), the same as battery_daemon. Time slicing between the two therefore never lets IDLE0 (priority 0) run. Past `CONFIG_ESP_TASK_WDT_TIMEOUT_S=5` (`sdkconfig.defaults:26`), BRICK-01 makes the board reboot.
   - `sched_yield` does not help: it only yields to tasks of equal priority. IDLE runs only if the task blocks, for example with `usleep()` of at least one tick (`CONFIG_FREERTOS_HZ=1000`).
   - CLAUDE.md BRICK-01 and TWDT-01 forbid raising the watchdog timeouts. `wdt_timeout_ms` must stay below the task-watchdog timeout.
3. **Unit mismatch.**
   - LED-01 AC27 asks for the `math` figures "in cycles/pixel at the stated CPU clock".
   - The app prints `ns_per_px`, and the script's patterns match `ns_per_px=\d+`.
   - `docs/dev/sdk/led.md:262-271` explains the conversion (×0.24 at 240 MHz). Its table is headed "cycles per pixel at 240 MHz", but every cell still reads "from `ledbench math`".

Audit of the other loops (origin/main):
- `apps/user/leds/leds.c:252-270` blocks in `duneos_input_select` with a `FRAME_US` timeout on every frame, and `led_strip_show` blocks in the kernel until the latch, so the demo yields.
- The `sdk/led` effect and maths functions are bounded per call: they take a pixel count and do no waiting loop.
- No defect of this kind is known outside `ledbench.c`. AC7 makes the Builder confirm that.

## Scope

- `tests/board/ledstrip.yaml`: every `ledbench` step becomes `run ledbench ...`. The comment header says why: ledbench is a user app deployed to `/sd/apps`, and only `run` searches there. It also gets the corrected unit note from AC5.
- `apps/user/ledbench/ledbench.c`: every timed loop of `bench_math()` and `bench_fx()` runs in bounded batches, with a blocking sleep between batches. The sleep is excluded from the measured time, and the printed figure keeps its meaning (time per pixel operation, at least 100 000 operations per figure).
- A pytest structure test that fails on today's `ledbench.c` and passes after the fix.
- `docs/dev/sdk/led.md` benchmark table filled with the measured figures, in units consistent with the app's output.
- CHANGELOG.md, the LED-01 rows of ROADMAP.md (strip row and §6 "Pending board runs"), and the CI pytest count floor in `.github/workflows/ci.yml` if the new test raises the count.

## Acceptance criteria

- [ ] AC1 — **Script uses `run`.** Every `command:` of `tests/board/ledstrip.yaml` that starts ledbench reads `run ledbench <args>`, with the same arguments and patterns as today, except AC5's unit if it changes.
  - Check: `grep -nE "command: ledbench" tests/board/ledstrip.yaml` prints nothing, and `grep -cE "command: run ledbench" tests/board/ledstrip.yaml` prints 27 (7 measurement steps + 20 `frames 10`).
- [ ] AC2 — **Header comment is accurate.** The header of `tests/board/ledstrip.yaml` says:
  - ledbench is deployed to `/sd/apps` by the `*-full` profiles;
  - a bare command resolves only in `/bin` and `/sd/bin`, which is why the steps use `run`.
  - It no longer says or implies that ledbench is a bare command. Checked by reading the file.
- [ ] AC3 — **Bench loops yield.** In `apps/user/ledbench/ledbench.c`, every loop that iterates `PIXEL_OPS` or the fx repetition count runs in batches, and each batch is followed by a blocking sleep (`usleep()` or `nanosleep()` of at least 1000 µs).
  - The time spent in that sleep is not counted in the reported figure: timing stops before the sleep and resumes after it.
  - Every figure still covers at least 100 000 pixel operations.
- [ ] AC4 — **Structure test.** `tools/dbt/tests/test_ledbench_yields.py` reads `apps/user/ledbench/ledbench.c` from the git index (not the working tree, per the CLAUDE.md lesson "Commit before you measure"). It fails if:
  - any `for`/`while` loop bounded by `PIXEL_OPS` or by the fx repetition count has no path to the sleeping batch helper (or a direct `usleep`/`nanosleep`) per batch; or
  - the file has no such sleep at all.
  - Mutation proof: the test fails on the origin/main 8b3fbcb6 version of `ledbench.c` (shown in the PR, for example by running it against that blob through a fixture), and `python3 tools/dbt.py test` passes on the delivered tree.
- [ ] AC5 — **One unit, everywhere.** The app's output, the script's patterns and the doc table use the same unit: `ns_per_px` stays the printed unit, and the doc table gives both ns per pixel (measured) and cycles per pixel at 240 MHz (derived, ns × 0.24).
  - The LED-01 AC27 wording "cycles/pixel" is met through the derived column. The script header and `docs/dev/sdk/led.md` say this in one sentence each.
  - Check: `grep -n "ns_per_px" apps/user/ledbench/ledbench.c tests/board/ledstrip.yaml` matches both files, and the doc table header names both units.
- [ ] AC6 — **Doc table filled.** `docs/dev/sdk/led.md`'s benchmark table no longer contains "from `ledbench math`".
  - It has one row per `bench` line of the script (11 function lines and 17 fx lines), filled from the AC8 board-run log. It has a T-Embed column, and a CardPuter column when that run happened; otherwise the cell says the figure is not yet measured.
  - Every fx figure is at most 3900 ns/px (LED-01 AC27). One where it is not is reported in the PR, not hidden.
  - `tools/dbt/tests/test_wiki_is_product_docs.py` still passes, so the doc carries no ticket ID or board-run wording.
- [ ] AC7 — **Loop audit recorded.** The PR description lists the loops checked in `apps/user/leds/leds.c` and `sdk/led/*.c` and says, for each, whether it can run longer than 1 s without blocking. Any loop that can is fixed with the same batch-and-sleep rule and covered by AC4's test or a sibling test.
- [ ] AC8 — **T-Embed board run.** `python3 tools/dbt.py shell script tests/board/ledstrip.yaml --usb 3-4 --log run.log` exits 0 on the T-Embed (t-embed-full flashed, `*-full` SD apps deployed). Then:
  - `ledbench math` prints every expected line;
  - the final `klog` step reports no alert;
  - the saved `ledstrip-klog.txt` contains no `previous reset: task watchdog` and no `alloc failed`;
  - the two `free` lines differ by at most 256 B.
  - The log is attached to or quoted in the PR.
- [ ] AC9 — **CardPuter board run.** The same command with `--usb 3-2` on the CardPuter (cardputer-full) meets the same conditions as AC8 when the board is connected. Otherwise it is listed as pending in ROADMAP.md §6.
- [ ] AC10 — **Build gates.**
  - `python3 tools/dbt.py build` in `apps/user/ledbench` succeeds for both boards with no new warning.
  - `python3 tools/dbt.py test` passes.
  - The CI pytest floor in `.github/workflows/ci.yml` is raised by the number of new test cases.
- [ ] AC11 — **Records.**
  - CHANGELOG.md has an entry for the two fixes.
  - ROADMAP.md's LED-01 AC27 row reflects the outcome of AC8 and AC9 (passed with the date, or pending with what is left).

## Out of scope

- Raising `CONFIG_ESP_TASK_WDT_TIMEOUT_S`, any other watchdog setting, or setting `wdt_timeout_ms` in ledbench's manifest to hide the stall.
- Moving ledbench to `apps/system/bin/`, into `apps_flash`, or changing the shell's lookup order (`shell_cmds.c`, `shell_run_path.h`). Flash stays minimal (ASSETS-01).
- Changing the app task priority or core affinity in the supervisor.
- The `sdk/led` algorithms themselves (beyond AC7 if a defect is found), the kernel `/dev/ledstrip0` driver, `lib/ledstrip/**`, `abi.h`, `symbols.c`, every `boards/**` and bspgen/boardgen output, and `profiles/**` (not needed by this fix).
- LED-01 AC28 (owner visual checks), and any audio, motor or credential use on the boards.

## Risks

- **Timing bias.** Sleep exclusion that is done wrong (a `now_ns()` taken after the sleep starts, or a batch so small that the clock read dominates) skews the figures. Batches must stay large enough that two clock reads per batch are negligible next to the batch's own time.
- **Cause attribution.** The watchdog snapshot names battery_daemon, not ledbench. The diagnosis (two priority-2 tasks time-slicing on core 0 and starving IDLE0) is reasoned from the code. AC8 is what confirms it: if the reset persists after the fix, the cause is elsewhere and the PR must say so.
- **Structure-test brittleness.** A regex-based test can be fooled by an equivalent loop written differently. Keep it on the loop bounds the file actually uses and prove it with the mutation run (AC4).
- **Index-reading trap.** The new test must read the git index and never a gitignored artefact (CLAUDE.md, LEG-38 and "Commit before you measure"). Stage the change before running the gates.
- **No kernel change.** Nothing here changes what the kernel links, so LEG-37 does not apply to the kernel. The board run is still the only proof that the reset is gone.

## Decisions

- **D1 — `run`, not a bin dir.** The script uses `run ledbench`, the existing convention for SD-resident user test apps (posix-suite, posix-05-06). Moving ledbench to `apps/system/bin` would ship a benchmark as a system command. Moving it to flash would go against flash-minimal.
- **D2 — Yield by blocking sleep between timed batches.** No `sched_yield`, which does not let a priority-0 IDLE task run, and no watchdog change.
- **D3 — `ns_per_px` stays the output unit.** Cycles per pixel at 240 MHz is a derived doc column. This keeps the script's patterns stable and meets LED-01's "cycles/pixel" wording.

## Open questions

- None.
