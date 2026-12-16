Status: APPROVED
Blocking questions: none
Files scope: kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/src/supervisor_policy.c, kernel/duneos_kernel/include/duneos/supervisor_policy.h, kernel/duneos_kernel/include/duneos/supervisor.h, kernel/duneos_kernel/src/vfs_dev.c, kernel/duneos_kernel/src/dev_select.c, kernel/duneos_kernel/include/duneos/dev_select.h, kernel/duneos_kernel/src/twdt_report.c, kernel/duneos_kernel/include/duneos/twdt_report.h, kernel/duneos_kernel/src/twdt_hook.c, kernel/duneos_kernel/src/symbols.c, kernel/duneos_kernel/include/duneos/osal.h, kernel/duneos_kernel/src/osal_freertos.c, kernel/duneos_kernel/src/osal_pthread.c, kernel/duneos_kernel/CMakeLists.txt, main/main.c, apps/user/launcher/launcher.c, apps/user/settings/settings.c, apps/user/wifi/wifi.c, apps/user/wifiscan/wifiscan.c, tests/host/Makefile, tests/host/test_twdt_report.c, tests/host/test_dev_select.c, tests/host/test_svc_policy.c, tools/dbt/tests/test_select_error_no_spin.py, docs/dev/kernel-internals.md, docs/user/running-apps.md, docs/adr/060-*.md, docs/adr/README.md, CHANGELOG.md, ROADMAP.md, CLAUDE.md
Depends on: none
Priority: 1
Delivered when: the orchestrator runs these checks on t-embed-release over the CDC usb_shell. (1) On the diagnostics-only commit (AC13), the repro shows the predicted devfs select-exhaustion line before the reset and the TWDT record after it. This confirms the root cause. (2) On the fix commit, the repro sequence passes 3 times in a row within one boot, on both the default PSRAM-exec build and the `--no-psram-exec` build. (3) On the fix commit, the `test_hang` check (AC14) shows a TWDT record that names `test_hang`.

# SPEC — TWDT-01: a killed app must not leave the board to trip the task watchdog

## Context

**The symptom.** On 2026-12-16 the T-Embed (profile t-embed-release) reset on the task watchdog. This happened three times, on both builds, after this sequence over usb_shell: `stop launcher`, then run -b and kill for settings, wifi, snake and radar, then `start launcher`, then `run -b /bin/iconcache.dap`. Two shorter sequences did not reproduce it: wifi alone, and launcher+radar alone. On the IRAM build the reset came during the second pass, while apps were launching.

**What can trip the task watchdog.** It watches only IDLE0 and IDLE1 (`sdkconfig.defaults:23-29`). A task that is blocked forever cannot trip it. A reset therefore needs a task at priority >0 that stays runnable on one core for 5 s. Every app task and the supervisor are pinned to core 0: apps at priority 2 (`supervisor.c:1431-1441`), the supervisor at priority 3 (`supervisor.c:1136-1143`).

### Root cause: confirmed from the code, pending board confirmation

1. **A kill deletes the task wherever it is.**
   - `duneos_supervisor_stop_by_name()` posts a forced exit (`supervisor.c:2239-2256`). `duneos_child_stop` and `restart_by_name` do the same (`:2178-2203`, `:2216-2237`).
   - `supervisor_task` then calls `osal_task_delete(msg.task)` (`supervisor.c:898-906`). Nothing checks what the task is doing at that moment.
   - Every app in the sequence spends almost all of its time blocked in `select()` on its input fd:
     - launcher: `launcher.c:546`
     - settings: `settings.c:1065`
     - wifi: `wifi.c:606`
     - snake, through sdk/game: `libgame.c:86`
     - radar: `radar.c:706`
   - The supervisor outranks the app on the same core, so a kill almost always lands while the app is inside `select()`.
2. **The select registration made by a killed task is never released.**
   - devfs has `DEVFS_MAX_SELECTS 4` registrations (`vfs_dev.c:300-309`). `devfs_start_select` claims one (`:320-354`).
   - Only `devfs_end_select` frees a registration (`:356-365`). It runs only in the selecting task's own `esp_vfs_select` epilogue, which a deleted task never reaches.
   - The supervisor's reaping closes the leaked fds (`supervisor.c:984-990`) but has no hook into this table.
   - Each kill of an app that is inside select therefore leaks one of the four registrations for good.
3. **When the table is full, select fails at once.** `devfs_start_select` returns `ESP_ERR_NO_MEM` (`vfs_dev.c:337`), so `select()` returns -1 immediately. (To check in the IDF v6.0.1 `components/vfs` source: that `esp_vfs_select` returns -1 without waiting on a start_select failure.)
4. **Some apps then busy-spin.** They treat -1 as a timeout and `continue`:
   - launcher: `launcher.c:546-552`
   - settings: `settings.c:1065-1068`
   - wifi: `wifi.c:606-609`
   - wifiscan: `wifiscan.c:584-586`

   snake (`libgame.c:87`) and radar (`radar.c:707`) quit instead.

   A spinning app at priority 2 on core 0 starves IDLE0. Five seconds later the task watchdog panics and the board reboots.
5. **This chain explains every observation:**
   - **Pass 1:**
     - stop launcher, kill settings, kill wifi and kill snake leak 4 registrations.
     - radar's first select fails and radar exits by itself.
     - `start launcher`: the launcher spins, and the reset follows about 5 s later. `run -b iconcache` happens to land inside that window. iconcache and wifi are bystanders: wifi is simply the third kill.
   - **Shorter sequences:**
     - wifi alone leaks 1 registration.
     - launcher+radar leaks 2.
     - Neither reaches the cap, so neither reproduces.
   - **IRAM build:**
     - Pass 1 leaks 4 registrations, and the launcher cannot be relaunched (exec pool), so nothing spins yet.
     - In pass 2, settings' select fails and settings spins, so the reset comes "during the app launches".
6. **Missing diagnostics.**
   - After a task-WDT reset, the next boot logs only `previous reset: task watchdog` (`main.c:60-74`).
   - The panic text ("Tasks currently running…") is captured only into the RAM klog ring (`klog.c:33`), which the reset wipes.
   - The RTC_NOINIT record pattern already exists in `liveness_guard.c:32-35,108-117`.

### Other kill hazards confirmed from the code (not the trigger here)

- **Display lock.** `drv_fb_st7789.c` holds its `s_lock` mutex across a full SPI DMA flush (`:145-148`, `:155-158`), with the transaction descriptor on the caller's stack (`st7789_hw.c:155-156,163-164`).
  - A kill during a flush leaves that mutex held by a deleted task. OSAL mutexes are priority-inheritance FreeRTOS mutexes waited on forever (`osal_freertos.c:131-142`).
  - Its holder pointer then names `slot->tcb`, which the next launch reuses (`supervisor.c:382`, `:522-525`).
  - The result is a hang or a stray priority inheritance, not by itself a TWDT.
- **Orphan pthreads.** An app's pthreads are not stopped when it is killed: only `msg.task` is deleted (`supervisor.c:906`), and `slot->threads` (`:338-341`) is only counted.
  - Not on this path: radar starts its thread only when `/dev/uart1` exists (`radar.c:667-683`), and the T-Embed declares only uart 0 (`boards/lilygo-t-embed-cc1101/board.yaml:63-67`).

### Suspects excluded by the code

- **TWDT subscription left after a kill.** There is no `esp_task_wdt_add` anywhere in the tree.
- **WiFi driver left running.** The wifi app never calls `duneos_wifi_*`. It starts `wifi_daemon` as a separate service (`wifi.c:120-131`), and that daemon owns the radio by design (`profiles/t-embed-release/profile.yaml:10`). This is not a resource of the killed app.

## Scope

### Fix design

**F1 — The kernel owns select registrations.**
- Move the devfs select table out of `vfs_dev.c` into a pure module (`dev_select.c`, no ESP-IDF include). Each registration records its owning task handle and task name.
- After `osal_task_delete()` in `supervisor_task`, reap every registration owned by the deleted task. This applies to every forced or normal exit: kill, Ctrl-C, crash, app WDT and stack overflow.
- A reaped registration is never notified again.

**F2 — A stop is a request, completed at a safe point, with a bounded fallback to force.**
- These requests mark the slot stop-pending instead of deleting the task immediately:
  - stop or restart by name
  - `duneos_child_stop`
  - parent-gone child stops
- These exported entry points become kernel wrappers, with the same names and signatures:
  - `select`
  - `usleep`
  - `sleep`
  - `nanosleep`
  - `duneos_recv`
- The wrappers are the safe points. A task with a pending stop leaves through the normal exit path, using the code the stop carries (143 for a stop by name, 130 for Ctrl-C). At that point it holds no driver lock and has no SPI transfer in flight.
- The supervisor wakes a stop-pending task that is blocked in a safe-point wait. The Builder chooses how, for example by triggering its select registration.
- If the task reaches no safe point within the grace period (`DUNEOS_STOP_GRACE_MS`, default 1000 ms), the supervisor forces the delete as it does today, and F1 still reaps.
- Crash, app-WDT and stack-overflow exits stay immediate.
- The decision is a pure function in `supervisor_policy.c`.

**F3 — An app does not busy-spin on a select error.**
- launcher, settings, wifi and wifiscan stop treating `select() < 0` like a timeout followed by `continue`.
- On an error they either wait one tick or exit. The Builder chooses per app.

### Diagnostics. These land first, as a diagnostics-only commit (AC13)

**D1 — TWDT record.**
- Use the ESP-IDF task-WDT ISR user hook (`esp_task_wdt_isr_user_handler`, or what IDF v6.0.1 provides; check it in the IDF tree). In ISR context, with no klog and no heap, it writes an RTC_NOINIT record before the panic. The record holds:
  - magic and checksum
  - the names of the tasks that triggered the watchdog (up to 4)
  - for each CPU, the name of the running task and its priority (and base priority, Q8)
  - uptime in ms
- The pure encode/validate/format code goes in `twdt_report.c`. The hook goes in `twdt_hook.c`.
- When the reset reason is `ESP_RST_TASK_WDT` and the record is valid, the next boot logs exactly:
  `previous reset: task watchdog — starved: <names>; CPU 0: '<task>' prio <p>; CPU 1: '<task>' prio <p>`
  (with `/<base>` after `<p>` if Q8 applies).
- Without a valid record the line stays `previous reset: task watchdog`. The liveness report keeps its precedence (`main.c:69-71`).

**D2 — Select exhaustion.** The first select refused for lack of a registration, per exhaustion episode, logs:
`[W][duneos/devfs] select: no free entry (4/4 held by '<n1>' '<n2>' '<n3>' '<n4>')`
- An episode ends when a registration is freed.
- A spinning caller must not flood the klog ring.

**D3 — How the stop ended.** The info line `'<name>' stopped` (`supervisor.c:951-952`) gains one of two endings:
- ` at a safe point after <N> ms`
- ` — forced after <G> ms, no safe point` (at warning level)

Every reap that freed k > 0 select registrations adds `'<name>': reaped <k> select registration(s)` at debug level, or at warning level on the forced path. A stopped app that still has live threads logs `'<name>' stopped with <t> thread(s) still running` at warning level.

### Headless repro (orchestrator, CDC usb_shell, `.duneos_port`)

**Setup:**
1. `python3 tools/dbt.py flash kernel` (board `lilygo-t-embed-cc1101`; for the IRAM build add `--no-psram-exec`, see Q1).
2. `python3 tools/dbt.py system flash --profile t-embed-release`.
3. Put `snake.dap` and `radar.dap` in `/sd/apps` (and `test_hang.dap` for AC14).
4. In the shell, send `reboot`. This is a software reset, so the next boot logs no "previous reset" line.

**One pass.** Wait 5 s after each `run -b`:

```
stop launcher
run -b /bin/settings.dap      ; kill settings
run -b /bin/wifi.dap          ; kill wifi
run -b /sd/apps/snake.dap     ; kill snake
run -b /sd/apps/radar.dap     ; kill radar
klog | grep devfs
start launcher
run -b /bin/iconcache.dap
(wait 20 s) ps
```

**Expected before the fix** (diagnostics commit):
- `kill radar` prints kill's error, because radar has already exited.
- `klog | grep devfs` shows the D2 line, held by `'launcher' 'settings' 'wifi' 'snake'`.
- Within about 6 s of `start launcher` the CDC port drops.
- After reconnecting, `klog` shows `previous reset: task watchdog — starved: IDLE0; CPU 0: '<app>' prio 2…`, where `<app>` is expected to be `launcher` (or `usb_shell`/`iconcache`, if the ISR lands on their round-robin slice).
- On the IRAM build, pass 2 shows the same record with `settings`.

**Expected after the fix:**
- Every kill logs `'<name>' stopped at a safe point after <N> ms` with N ≤ 1000.
- `kill radar` succeeds.
- There is no devfs line.
- `ps` answers after each pass.
- The port never drops through 3 consecutive passes in one boot.
- `klog | grep "previous reset"` prints nothing at the end.

## Acceptance criteria

- [ ] AC1 — `python3 tools/dbt.py flash kernel --build-only` passes with no new warning, and `python3 tools/dbt.py buildall` passes.
- [ ] AC2 — `python3 tools/dbt.py test` and `make -C tests/host test` pass, including every test named below.
- [ ] AC3 — `tests/host/test_dev_select.c` builds `dev_select.c` from the shipped source with `-Werror` and passes:
  - `test_reap_frees_owned_entries`
  - `test_reap_keeps_other_owners`
  - `test_notify_skips_reaped_entry`
  - `test_exhaustion_logged_once_per_episode`
  - `test_exhaustion_names_owners`

  `vfs_dev.c` no longer defines its own `s_selects` table.
- [ ] AC4 — `supervisor_task` calls the select reap for the deleted task on every exit path, right after `osal_task_delete`. You can check this in `supervisor.c`.
- [ ] AC5 — `tests/host/test_svc_policy.c` passes the new tests for the pure stop-decision function:
  - `test_stop_at_safe_point_exits`
  - `test_stop_forces_after_grace`
  - `test_fault_exits_stay_immediate` (crash, app WDT, stack overflow)
  - `test_stop_code_preserved` (143 by name, 130 by Ctrl-C)
- [ ] AC6 — In `symbols.c`, the rows `select`, `usleep`, `sleep`, `nanosleep` and `duneos_recv` point at kernel wrappers that honour a pending stop. The exported names are unchanged, and so is `DUNEOS_ABI_VERSION` (Q4).
- [ ] AC7 — `tests/host/test_twdt_report.c` passes:
  - `test_record_roundtrip`
  - `test_record_taken_once`
  - `test_record_rejects_garbage` (bad magic and bad checksum)
  - `test_names_truncated`
  - `test_line_format` (the exact D1 string)
- [ ] AC8 — `main.c` prints the D1 line on a task-WDT reset that has a valid record, and the plain line without one.
- [ ] AC9 — `tools/dbt/tests/test_select_error_no_spin.py::test_no_app_loop_spins_on_select_error` fails if any of `launcher.c`, `settings.c`, `wifi.c` or `wifiscan.c` treats `select()` < 0 like a timeout followed by `continue`. It passes on the delivered tree.
- [ ] AC10 — Docs:
  - `docs/adr/060-*.md` records the stop-as-request decision, safe points, the grace period, the forced fallback and select ownership (Q5).
  - `docs/adr/README.md` indexes it.
  - The "Software WDT and crash recovery" section of `docs/dev/kernel-internals.md` and `docs/user/running-apps.md` (kill latency) describe the new behaviour.
  - `CHANGELOG.md` has an entry.
  - `ROADMAP.md` gains exactly one TWDT-01 line and stays under 262144 B.
  - `CLAUDE.md` gains a Hard-Won Lesson, and its ADR count is corrected in both places (lines 218 and 329).
- [ ] AC11 — Existing behaviour is kept: `test_child_wait` and the shell tests pass unchanged, so Ctrl-C still gives 130 and kill still gives 143.
- [ ] AC12 — Each of the D3 log lines is reached from `supervisor.c`, with the exact texts given in Scope.
- [ ] AC13 — `git log` shows a diagnostics-only commit (D1, D2, D3, their tests and the `dev_select` extraction, with no change in behaviour) before the commit that changes how stops work (F1 reap, F2, F3).
- [ ] AC14 — On the board, `run /sd/apps/test_hang.dap` resets the board, and the next boot's `klog` contains `previous reset: task watchdog — starved: IDLE0` and `CPU 0: 'test_hang' prio 2`.
- [ ] AC15 — On the board, on the AC13 diagnostics commit, the repro gives the "before" observations above.
- [ ] AC16 — On the board, on the fix commit, the repro gives the "after" observations above for 3 consecutive passes in one boot, on both builds.

**Note for the Builder:**
- Commit your work as new commits before running the gates, because the tests read the git index. Never `git commit --amend`.
- Run builds and tests only through `python3 tools/dbt.py …` and `make -C tests/host test`.
- `ROADMAP.md` is about 140 B under its cap: add one line, and trim elsewhere if needed.

## Board run (headless acceptance)

Over the CDC `usb_shell` (`.duneos_port`), after `python3 tools/dbt.py flash kernel` and `python3 tools/dbt.py system flash --profile <profile>`, then `reboot` so no "previous reset" line exists. `snake.dap` and `radar.dap` in `/sd/apps`.

**T-Embed, `t-embed-release`.** Three passes of the sequence in one boot, no reset between them: `stop launcher`; `run -b` then `kill` after 5 s for `settings`, `wifi`, `snake`, `radar`; `start launcher`; `run -b /bin/iconcache.dap`; wait 20 s; `ps`.
Then the kill loop: `start launcher`, and ten times `run -b /bin/settings.dap`, wait 2 s, `kill settings`.
Expected: the port never drops; `ps` answers after every pass; `klog | grep "previous reset"` prints nothing; `klog | grep devfs` prints no `select: no free entry` line; each kill logs `'<name>' stopped at a safe point after <N> ms` with N at most 1000 (an `iconcache` or `radar` that ended on its own logs no stop line); `kill radar` succeeds when radar is still running; `meminfo` free internal RAM after the ten kills is within 1 KiB of before.
**CardPuter, `cardputer-full`.** The same with the apps this profile has (replace snake/radar by two of `files`, `i2cscope`, `waves`, `drview`); `launcher` stopped and restarted; the ten-kill loop on `settings`.

**Diagnostics check (AC14/AC15).** `run /sd/apps/test_hang.dap` resets the board; the next boot's `klog` has `previous reset: task watchdog — starved: IDLE0; CPU 0: 'test_hang' prio 2`.

## Out of scope

- bspgen-generated files; `board.yaml`; the init profiles.
- The WiFi driver lifecycle: `wifi_daemon` owns the radio by design.
- Exec pool fragmentation on the IRAM build (Q7).
- Stopping an app's pthreads when the app is killed (Q6). Only the D3 warning is in scope.
- The `abi.h` version and the API table.
- Restructuring app loops beyond the select error path.

## Risks

- **Leak on every forced delete.** `esp_vfs_select`'s own allocations (the semaphore and per-VFS fd sets, in the kernel heap) still leak on each forced delete inside select. F2 makes this rare, but it remains on the fallback path. A `free` check after 10 kill cycles is a useful measurement.
- **Kill becomes asynchronous.** For up to the grace period, `start <name>`/`run -b <name>` may still see the app as running and answer EALREADY or "already running".
- **A forced delete can still leave the fb mutex held.** This happens if an app is mid-flush and reaches no safe point. It is accepted, and D3 makes it visible (Q9).
- **The ISR hook must stay minimal.** It runs in the TWDT ISR on a wedged system. It must not take locks or allocate, and its frame must stay small. Check in IDF v6.0.1 that the hook runs before `task_wdt_timeout_abort()`.
- **Stack depth (LEG-37).** The wrappers add a frame on every sleep/select. Captured bins and deep paths must keep their margins: build, then run on the board.
- **Untested prediction.** Prediction 3 (that `esp_vfs_select` fails immediately) has not been checked against the IDF source. AC15 is the real confirmation.

## Open questions

- Q1 — PSRAM-EXEC-01 and the `--no-psram-exec` flag are not on this branch's base (7277ad73). This base has only the IRAM exec pool.
  Default: deliver on this base. AC16 runs both builds once PSRAM-EXEC-01 is on main. If it is not merged by delivery, run the IRAM build 3× now, and run the PSRAM-exec build after rebasing.
  Answer: deliver on this base. AC16 runs both builds once PSRAM-EXEC-01 is on main. If it is not merged by delivery, run the IRAM build 3× now, and run the PSRAM-exec build after rebasing. (default applied automatically)
- Q2 — How far should the fix go? Options: F1 + F3 only (minimal), or F1 + F2 + F3 (which also releases locks and SPI held at kill).
  Default: F1 + F2 + F3. The need asks that every resource a killed app holds is released, and the fb lock hazard is confirmed from the code.
  Answer: F1 + F2 + F3. The need asks that every resource a killed app holds is released, and the fb lock hazard is confirmed from the code. (default applied automatically)
- Q3 — Grace period value and mechanism.
  Default: `DUNEOS_STOP_GRACE_MS 1000` as a define in `supervisor_policy.h`, not a Kconfig option. It is above the longest app tick (150 ms) and below the 5 s watchdog.
  Answer: `DUNEOS_STOP_GRACE_MS 1000` as a define in `supervisor_policy.h`, not a Kconfig option. It is above the longest app tick (150 ms) and below the 5 s watchdog. (default applied automatically)
- Q4 — Does re-pointing exported symbols to wrappers bump the ABI?
  Default: no. The names, signatures and API table are unchanged.
  Answer: no. The names, signatures and API table are unchanged. (default applied automatically)
- Q5 — Should this be a new ADR or an addendum?
  Default: new ADR 060, leaving 057 and 058 to work in flight. Update `docs/adr/README.md` and both ADR counts in `CLAUDE.md`.
  Answer: new ADR 060, leaving 057 and 058 to work in flight. Update `docs/adr/README.md` and both ADR counts in `CLAUDE.md`. (default applied automatically)
- Q6 — Orphan pthreads after a kill.
  Default: out of scope. Add the D3 warning only, and record a ROADMAP follow-up inside the single allowed line, if it fits.
  Answer: out of scope. Add the D3 warning only, and record a ROADMAP follow-up inside the single allowed line, if it fits. (default applied automatically)
- Q7 — On the IRAM build, `start launcher` may fail because of exec pool fragmentation.
  Default: tolerated. A pass means no reset and `ps` answers, and a launch error message is accepted.
  Answer: tolerated. A pass means no reset and `ps` answers, and a launch error message is accepted. (default applied automatically)
- Q8 — FreeRTOS may not expose a base-priority read (`uxTaskBasePriorityGet*`) from an ISR.
  Default: record the current priority always, and the base priority only if the API exists. Without it, the line shows `prio <p>` only.
  Answer: record the current priority always, and the base priority only if the API exists. Without it, the line shows `prio <p>` only. (default applied automatically)
- Q9 — On the forced path, should the supervisor also wait while the target holds a known kernel mutex, such as the fb `s_lock`?
  Default: no. Accept and log it, because F2 makes the forced path the exception.
  Answer: no. Accept and log it, because F2 makes the forced path the exception. (default applied automatically)
- Q10 — Should `DEVFS_MAX_SELECTS` (4) be raised?
  Default: keep 4. With F1, only live selects count, and D2 reports exhaustion.
  Answer: keep 4. With F1, only live selects count, and D2 reports exhaustion. (default applied automatically)
- Q11 — Should the RTC memory also keep the tail of the klog ring, so that the D2 line survives a reset?
  Default: no. Keep the structured D1 record, and have the repro read `klog | grep devfs` before the trigger.
  Answer: no. Keep the structured D1 record, and have the repro read `klog | grep devfs` before the trigger. (default applied automatically)

### Board run 2026-12-16 (orchestrator, head a2fcfdc4)

- T-Embed, `t-embed-release`: the reproduction sequence (stop launcher; settings, wifi, snake, radar each run then killed after 5 s; start launcher; iconcache) passed 3 times in one boot with no reset (before the fix: task-watchdog reset on pass 1). Then 10 run/kill cycles of settings: no reset, launcher back. klog: 11 "stopped at a safe point after 1-2 ms", 0 "forced after", no panic/canary/watchpoint/task-watchdog line.
- CardPuter, `cardputer-full`: the sequence with the apps that fit (settings, snake) passed 3 times, then 10 run/kill cycles of settings: no reset, launcher back, 11 safe-point stops, 0 forced, no alert; internal free 74588 after.
- Found, not caused by this change: on the CardPuter the `wifi` app brings up the radio and `wifi_daemon` (free 83176 → 18640, largest 7680). `/tmp` can then no longer be written, so the shell cannot write the per-child exec-args file and still runs the bin without its arguments (`kill wifi` → "usage: kill <name>..."). The shell must refuse the command with a message instead (tracked separately); the RAM side is RAM-02.
